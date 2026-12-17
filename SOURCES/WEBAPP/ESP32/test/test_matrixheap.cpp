// Host tests for the size of the largest Preset and the heap blocks the matrix model's JSON needs.
// On the board the largest free block is some 64 KB, so no block may be larger than the text being
// built or parsed. Measuring the blocks needs glibc; the size is checked everywhere.
// Embedded mode: ArduinoJson as on the board, where a number has 7 digits (10 on a computer).
// Run: SOURCES/WEBAPP/ESP32/test/run.sh (runs all host tests)
// Links: matrixmodel.cpp AudioFilterFactory.cpp
// Uses: ArduinoJson
// Defines: ARDUINOJSON_EMBEDDED_MODE=1
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include "../aurora/matrixmodel.h"

struct NullPort : MatrixPort
{
  void writeGain(MatrixChannelKind, int, double) override {}
  void writeRoute(int, int) override {}
  void writeSource(int, uint32_t) override {}
  void writePolarity(int, bool) override {}
  void writeDelay(int, int) override {}
  void writeSpdifOut(uint32_t, uint32_t) override {}
  void waitMs(int) override {}
  void startHold() override {}
  void endHold(int) override {}
  void writeBiquad(MatrixChannelKind, int, int, const float*, const float*) override {}
  void writeAddOn(const MatrixAddOn&) override {}
};

static void edit(MatrixModel& m, const char* json)
{
  DynamicJsonDocument doc(1024);
  assert(!deserializeJson(doc, json));
  assert(m.apply(doc.as<JsonObject>(), 0).ok());
}

static const int kBiquads = 30;  // the matrix plugin

// The longest texts ArduinoJson writes for numbers in the model's ranges, found by trying every
// float in them: 7 digits and a point, for a gain also a sign and an exponent.
#define LONGEST_GAIN "-1.234567e-38"
#define LONGEST_SLOT "\"freq\":1000.123,\"q\":0.123456,\"gain\":" LONGEST_GAIN ",\"slope\":0.123456"

// A name of 16 bytes that all take two in JSON, different for each n; as it stands in a JSON text.
static std::string longestName(int n)
{
  std::string s;
  for (int bit = 0; bit < MATRIX_NAME_LEN; bit++)
    s += n >> bit & 1 ? "\\\\" : "\\\"";
  return s;
}

// The largest Preset the model can write: every Channel full of HP Slots (the most fields), every
// name and number with the longest text, every switch false (longer than true), codes and
// delay with the most digits, and every Link of both sides. Each aspect is ticked on every Channel
// that offers it, all in the first Link: a list of them is longer than lists of one.
// gainInputs: the Input channels with Source, mute and gain, as given to the model.
static void fill(MatrixModel& m, int gainInputs)
{
  char json[256];
  edit(m, ("{\"ch\":\"preset\",\"name\":\"" + longestName(0) + "\"}").c_str());
  edit(m, "{\"ch\":\"spdif\",\"sel\":327680}");
  m.setAddOn({ true, 255, 255, 255 });
  for (int c = 0; c < 12; c++)
  {
    const char* ch = c < 4 ? "bus" : "out";
    const int idx = c < 4 ? c : c - 4;
    snprintf(json, sizeof(json), "{\"ch\":\"%s\",\"idx\":%d,\"name\":\"%s\"}", ch, idx, longestName(c).c_str());
    edit(m, json);
    if (c < gainInputs || c >= 4)  // a filter-only Input channel: name and Slots only
    {
      snprintf(json, sizeof(json), "{\"ch\":\"%s\",\"idx\":%d,\"mute\":false,\"gain\":" LONGEST_GAIN ",%s}", ch, idx,
               c < 4 ? "\"source\":131072" : "\"delayUs\":40000");
      edit(m, json);
    }
    for (int k = 0; k < kBiquads; k++)
    {
      snprintf(json, sizeof(json), "{\"ch\":\"%s\",\"idx\":%d,\"slot\":{\"op\":\"add\",\"type\":\"hp\",\"order\":1," LONGEST_SLOT "}}", ch, idx);
      edit(m, json);
    }
  }
  for (const char* side : { "bus", "out" })
  {
    const bool bus = strcmp(side, "bus") == 0;
    const int links = bus ? MATRIX_MAX_BUS_LINKS : MATRIX_MAX_OUT_LINKS;
    for (int i = 0; i < links; i++)
    {
      snprintf(json, sizeof(json), "{\"link\":{\"side\":\"%s\",\"op\":\"add\"}}", side);
      edit(m, json);
      snprintf(json, sizeof(json), "{\"link\":{\"side\":\"%s\",\"i\":%d,\"name\":\"%s\"}}", side, i, longestName(i).c_str());
      edit(m, json);
    }
    for (const char* aspect : { "mute", "filters", "gain", "delay", "polarity" })
    {
      if (bus && (strcmp(aspect, "delay") == 0 || strcmp(aspect, "polarity") == 0))
        continue;
      const int channels = !bus ? 8 : strcmp(aspect, "filters") == 0 ? 4 : gainInputs;  // the others: Filters only
      for (int ch = 0; ch < channels; ch++)
      {
        snprintf(json, sizeof(json), "{\"link\":{\"side\":\"%s\",\"i\":%d,\"aspect\":\"%s\",\"ch\":%d,\"on\":true}}",
                 side, 0, aspect, ch);
        edit(m, json);
      }
    }
  }
}

// Export and Import: POST /matrix/import takes the largest Preset the model can write.
static void theLargestPresetCanBeImportedAgain(int gainInputs)
{
  NullPort port;
  MatrixModel full(port, 4, 8, kBiquads, MATRIX_MAX_DELAY_SAMPLES, gainInputs);
  fill(full, gainInputs);
  const std::string preset = full.savePreset();
  printf("largest Preset: %u bytes, import limit %u\n", (unsigned)preset.size(), (unsigned)MATRIX_PRESET_MAX_BYTES);
  assert(preset.size() <= MATRIX_PRESET_MAX_BYTES);
  MatrixModel other(port, 4, 8, kBiquads, MATRIX_MAX_DELAY_SAMPLES, gainInputs);
  assert(other.importPreset(preset, 0, 0).ok());
  assert(other.savePreset() == preset);
}

#ifdef __GLIBC__

// A malloc of its own (operator new uses it too): records the largest block asked for, and
// refuses blocks above a limit like a fragmented heap.
static size_t largest = 0;
static size_t limit = (size_t)-1;

extern "C" void* __libc_malloc(size_t size);
extern "C" void* malloc(size_t size) __THROW
{
  if (size > largest) largest = size;
  return size > limit ? NULL : __libc_malloc(size);
}

static void stateNeedsNoBlockLargerThanItsText(const MatrixModel& full)
{
  largest = 0;
  const std::string state = full.stateJson();
  const size_t block = largest;
  printf("state: %u bytes, largest block %u\n", (unsigned)state.size(), (unsigned)block);
  assert(block <= state.size() + 1);
}

static void storedPresetNeedsNoBlockLargerThanItsText(const MatrixModel& full)
{
  largest = 0;
  const std::string preset = full.savePreset();
  const size_t block = largest;
  printf("Preset: %u bytes, largest block %u\n", (unsigned)preset.size(), (unsigned)block);
  assert(block <= preset.size() + 1);
}

static void parsingAPresetNeedsNoBlockNearTheFileSize(const MatrixModel& full)
{
  std::string file = full.savePreset();
  MatrixModel::ParsedPreset parsed;
  largest = 0;
  assert(full.parsePreset(&file[0], parsed).empty());
  const size_t block = largest;
  printf("parse: %u bytes, largest block %u\n", (unsigned)file.size(), (unsigned)block);
  assert(block <= file.size() * 2 / 3);
}

// Runs f with no heap block above max; true if it ran out of memory.
template <typename F>
static bool runsOutOfMemory(size_t max, F f)
{
  limit = max;
  bool thrown = false;
  try { f(); }
  catch (const std::bad_alloc&) { thrown = true; }
  limit = (size_t)-1;
  return thrown;
}

// A JSON document without memory drops every value: that must not look like a complete text.
static void withoutMemoryNoIncompleteTextIsBuilt()
{
  NullPort port;
  MatrixModel empty(port, 4, 8, kBiquads, MATRIX_MAX_DELAY_SAMPLES, 2);  // its texts are shorter than the documents
  const size_t stateSize = empty.stateJson().size(), presetSize = empty.savePreset().size();
  assert(runsOutOfMemory(stateSize + 1, [&]() { empty.stateJson(); }));
  assert(runsOutOfMemory(presetSize + 1, [&]() { empty.savePreset(); }));
  std::string file = empty.savePreset();
  MatrixModel::ParsedPreset parsed;
  assert(runsOutOfMemory(1000, [&]() { empty.parsePreset(&file[0], parsed); }));
}

#endif

int main()
{
  theLargestPresetCanBeImportedAgain(2);  // the matrix plugin
  theLargestPresetCanBeImportedAgain(4);  // a plugin with a gain block on every Input channel
#ifdef __GLIBC__
  NullPort port;
  MatrixModel full(port, 4, 8, kBiquads, MATRIX_MAX_DELAY_SAMPLES, 2);
  fill(full, 2);
  stateNeedsNoBlockLargerThanItsText(full);
  storedPresetNeedsNoBlockLargerThanItsText(full);
  parsingAPresetNeedsNoBlockNearTheFileSize(full);
  withoutMemoryNoIncompleteTextIsBuilt();
#else
  printf("heap blocks skipped: needs glibc to measure them\n");
#endif
  printf("all tests passed\n");
  return 0;
}
