// Host tests for the heap blocks the matrix model's JSON needs. On the board the largest free
// block is some 64 KB, so no block may be larger than the text being built or parsed.
// Run: SOURCES/WEBAPP/ESP32/test/run.sh (runs all host tests)
// Links: matrixmodel.cpp AudioFilterFactory.cpp
// Uses: ArduinoJson
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include "../aurora/matrixmodel.h"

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

struct NullPort : MatrixPort
{
  void writeGain(MatrixChannelKind, int, double) override {}
  void writeRoute(int, int) override {}
  void writeSource(int, uint32_t) override {}
  void writePolarity(int, bool) override {}
  void writeDelay(int, int) override {}
  void writeSpdifOut(uint32_t, uint32_t) override {}
  void waitMs(int) override {}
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

// Every Channel full of HP Slots (the most fields) under the longest names, and every Link of
// both sides, each aspect ticked on every Channel that offers it.
static void fill(MatrixModel& m)
{
  char json[256];
  edit(m, "{\"ch\":\"preset\",\"name\":\"0123456789abcdef\"}");
  m.setAddOn({ true, 0x40, 1, 2 });
  for (int c = 0; c < 12; c++)
  {
    const char* ch = c < 4 ? "bus" : "out";
    const int idx = c < 4 ? c : c - 4;
    snprintf(json, sizeof(json), "{\"ch\":\"%s\",\"idx\":%d,\"name\":\"Channel 6789ab%02d\"}", ch, idx, c);
    edit(m, json);
    for (int k = 0; k < kBiquads; k++)
    {
      snprintf(json, sizeof(json), "{\"ch\":\"%s\",\"idx\":%d,\"slot\":{\"op\":\"add\",\"type\":\"hp\",\"freq\":%d.5}}", ch, idx, 1000 + k);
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
      snprintf(json, sizeof(json), "{\"link\":{\"side\":\"%s\",\"i\":%d,\"name\":\"Link 6789abcdef%d\"}}", side, i, i);
      edit(m, json);
    }
    for (const char* aspect : { "mute", "filters", "gain", "delay", "polarity" })
    {
      if (bus && (strcmp(aspect, "delay") == 0 || strcmp(aspect, "polarity") == 0))
        continue;
      const int channels = !bus ? 8 : strcmp(aspect, "filters") == 0 ? 4 : 2;  // Input 3/4: Filters only
      for (int ch = 0; ch < channels; ch++)
      {
        snprintf(json, sizeof(json), "{\"link\":{\"side\":\"%s\",\"i\":%d,\"aspect\":\"%s\",\"ch\":%d,\"on\":true}}",
                 side, ch % links, aspect, ch);
        edit(m, json);
      }
    }
  }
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

int main()
{
  NullPort port;
  MatrixModel full(port, 4, 8, kBiquads, MATRIX_MAX_DELAY_SAMPLES, 2);
  fill(full);
  stateNeedsNoBlockLargerThanItsText(full);
  storedPresetNeedsNoBlockLargerThanItsText(full);
  parsingAPresetNeedsNoBlockNearTheFileSize(full);
  withoutMemoryNoIncompleteTextIsBuilt();
  printf("all tests passed\n");
  return 0;
}

#else

int main()
{
  printf("skipped: needs glibc to measure the heap blocks\n");
  return 0;
}

#endif
