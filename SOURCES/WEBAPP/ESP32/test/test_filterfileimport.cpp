// Host tests for the Filter file import into a matrix Channel (filterfilechannel.cpp): the file
// replaces the Filter row as one patch through the model, with the Channel's limits, its
// Links and the Preset conflict, and a rejected file changes and writes nothing.
// Run: SOURCES/WEBAPP/ESP32/test/run.sh (runs all host tests)
// Links: filterfilechannel.cpp filterfile.cpp matrixmodel.cpp AudioFilterFactory.cpp
// Uses: ArduinoJson
#include <cassert>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include "../aurora/filterfilechannel.h"

// Counts the DSP writes; what is written is the model's business (test_matrixmodel.cpp).
struct CountingPort : MatrixPort
{
  int writes = 0;
  int biquads = 0;
  void writeGain(MatrixChannelKind, int, double) override { writes++; }
  void writeRoute(int, int) override { writes++; }
  void writeSource(int, uint32_t) override { writes++; }
  void writePolarity(int, bool) override { writes++; }
  void writeDelay(int, int) override { writes++; }
  void writeSpdifOut(uint32_t, uint32_t) override { writes++; }
  void waitMs(int) override {}
  void startHold() override {}
  void endHold(int) override {}
  void writeBiquad(MatrixChannelKind, int, int, const float*, const float*) override { writes++; biquads++; }
  void writeAddOn(const MatrixAddOn&) override { writes++; }
};

struct Import
{
  MatrixEditStatus status;
  std::vector<std::string> errors;
};

// What the firmware does with POST /matrix/filterfile: parse, then apply.
static Import import(MatrixModel& m, const char* ch, int idx, const std::string& text, int preset = 0)
{
  FilterFileRow row;
  Import r;
  r.status = parseFilterFileFor(m, ch, idx, text.data(), text.size(), row, r.errors);
  if (r.status != MATRIX_EDIT_OK)
    return r;
  const MatrixEditResult edit = applyFilterFile(m, ch, idx, preset, row, 1000);
  r.status = edit.status;
  if (!edit.ok())
    r.errors.push_back(edit.reason);
  return r;
}

static std::string patch(MatrixModel& m, const char* json)
{
  DynamicJsonDocument doc(512);
  assert(!deserializeJson(doc, json));
  return m.apply(doc.as<JsonObject>(), 0).reason;
}

static DynamicJsonDocument stateOf(const MatrixModel& m)
{
  DynamicJsonDocument doc(65536);
  assert(!deserializeJson(doc, m.stateJson()));
  return doc;
}

static std::string exampleFile()
{
  std::string path = __FILE__;
  path = path.substr(0, path.find_last_of("/\\") + 1) + "../../../filterfile/example.txt";
  std::ifstream in(path.c_str(), std::ios::binary);
  assert(in);
  std::stringstream ss;
  ss << in.rdbuf();
  return ss.str();
}

static const char* const kHead = "aurora-filter 1\nfs 48000\n";
// A valid PEQ block (reference coefficients from vectors.json).
static const char* const kPeq =
  "PEQ f=1000 gain=3 Q=1\n"
  "  1.021474096402299 -1.8796730201312601 0.8744185481232504 -1.8796730201312601 0.8958926445255495\n";

static std::string nameOf(const MatrixModel& m, const char* side, int idx)
{
  return stateOf(m)[side][idx]["name"].as<const char*>();
}

static void importNamed(MatrixModel& m, int out, const std::string& name)
{
  const Import r = import(m, "out", out, std::string(kHead) + "name " + name + "\n" + kPeq);
  for (size_t i = 0; i < r.errors.size(); i++) printf("%s\n", r.errors[i].c_str());
  assert(r.status == MATRIX_EDIT_OK);
}

// A taken name is numbered, not refused: the first Channel becomes (1), further ones (n).
static void takenNamesAreNumbered()
{
  CountingPort port;
  MatrixModel m(port, 2, 8, 10, 1920);
  importNamed(m, 0, "Woofer");
  assert(nameOf(m, "outs", 0) == "Woofer");
  importNamed(m, 0, "Woofer");  // the same Channel again
  assert(nameOf(m, "outs", 0) == "Woofer");
  importNamed(m, 3, "woofer");
  assert(nameOf(m, "outs", 0) == "Woofer (1)" && nameOf(m, "outs", 3) == "woofer (2)");
  m.undo();  // one step takes back both names
  assert(nameOf(m, "outs", 0) == "Woofer" && nameOf(m, "outs", 3) == "Output 4");
  importNamed(m, 3, "Woofer");
  importNamed(m, 4, "Woofer");  // the plain name is free again, the family goes on
  assert(nameOf(m, "outs", 4) == "Woofer (3)");
  importNamed(m, 3, "Woofer");  // an updated file keeps the number
  assert(nameOf(m, "outs", 3) == "Woofer (2)");
  assert(patch(m, "{\"ch\":\"out\",\"idx\":0,\"name\":\"Mid\"}").empty());
  importNamed(m, 5, "Woofer");  // gaps are not filled
  assert(nameOf(m, "outs", 5) == "Woofer (4)");
  importNamed(m, 6, "Woofer (2)");  // the number is replaced, not appended to
  assert(nameOf(m, "outs", 6) == "Woofer (5)" && nameOf(m, "outs", 3) == "Woofer (2)");
  importNamed(m, 7, "Tweeter (2)");  // a free name stays as it is
  assert(nameOf(m, "outs", 7) == "Tweeter (2)");
  assert(!patch(m, "{\"ch\":\"out\",\"idx\":0,\"name\":\"Tweeter (2)\"}").empty());  // typed: still refused
}

static void numberedNamesFitAndLabelsStay()
{
  CountingPort port;
  MatrixModel m(port, 2, 8, 10, 1920);
  importNamed(m, 0, "Subwoofer links");
  importNamed(m, 1, "Subwoofer links");
  importNamed(m, 2, "Subwoofer links");  // a cut base still belongs to the family
  assert(nameOf(m, "outs", 0) == "Subwoofer li (1)" && nameOf(m, "outs", 1) == "Subwoofer li (2)");
  assert(nameOf(m, "outs", 2) == "Subwoofer li (3)");
  importNamed(m, 3, "Tieftoner-L\xc3\xa4\xc3\xa4");  // the cut at 12 bytes would split the first umlaut
  importNamed(m, 4, "Tieftoner-L\xc3\xa4\xc3\xa4");
  assert(nameOf(m, "outs", 4) == "Tieftoner-L (2)");
  assert(patch(m, "{\"ch\":\"out\",\"idx\":6,\"name\":\"Mid\"}").empty());
  importNamed(m, 5, "Output 8");  // Output 8 keeps its default label
  assert(nameOf(m, "outs", 5) == "Output 8 (2)" && nameOf(m, "outs", 7) == "Output 8");
  importNamed(m, 5, "Output 7");  // the label is reserved although Output 7 is "Mid"
  assert(nameOf(m, "outs", 5) == "Output 7 (2)" && nameOf(m, "outs", 6) == "Mid");
}

static void theExampleReplacesAnOutputsFilterRow()
{
  CountingPort port;
  MatrixModel m(port, 2, 8, 10, 1920);
  assert(patch(m, "{\"ch\":\"out\",\"idx\":0,\"gainBypass\":true,\"delayBypass\":true,"
                  "\"slot\":{\"op\":\"add\",\"type\":\"peq\",\"freq\":50}}").empty());
  port.writes = port.biquads = 0;

  const Import r = import(m, "out", 0, exampleFile());
  assert(r.status == MATRIX_EDIT_OK && r.errors.empty());

  DynamicJsonDocument st = stateOf(m);
  JsonObject o = st["outs"][0];
  assert(std::string(o["name"].as<const char*>()) == "Woofer L");
  assert(o["gain"] == -3.0f && o["gainBypass"] == false);
  assert(o["delaySamples"] == 60 && o["delayBypass"] == false && o["polarity"] == true);
  JsonArray slots = o["slots"];
  assert(slots.size() == 5);  // the LR48 is one Slot
  assert(std::string(slots[0]["type"].as<const char*>()) == "hp" && slots[0]["order"] == 3);
  assert(std::string(slots[1]["design"].as<const char*>()) == "lr" && slots[1]["order"] == 8);
  assert(slots[1]["freq"] == 2500.0f);
  assert(slots[2]["q"] == 2.5f && slots[2]["gain"] == -4.0f);
  assert(std::string(slots[3]["type"].as<const char*>()) == "hshelf");
  assert(std::fabs(slots[3]["slope"].as<double>() - 0.7) < 1e-6);
  assert(slots[3]["bypass"] == true && slots[4]["bypass"] == false);
  assert(o["used"] == 9);
  assert(port.biquads > 0);  // the DSP gets the new filters
  assert(m.dirty());         // Autosave stores it
}

static void missingLinesAreNeutralAndTheNameIsKept()
{
  CountingPort port;
  MatrixModel m(port, 2, 8, 10, 1920);
  assert(patch(m, "{\"ch\":\"out\",\"idx\":3,\"name\":\"Tweeter\",\"gain\":-6,\"delayUs\":1000,\"polarity\":true,"
                  "\"slot\":{\"op\":\"add\",\"type\":\"peq\",\"freq\":50}}").empty());
  assert(import(m, "out", 3, kHead).status == MATRIX_EDIT_OK);
  JsonObject o = stateOf(m)["outs"][3];
  assert(std::string(o["name"].as<const char*>()) == "Tweeter");
  assert(o["gain"] == 0 && o["delaySamples"] == 0 && o["polarity"] == false && o["slots"].size() == 0);
}

static void aRejectedFileChangesAndWritesNothing()
{
  CountingPort port;
  MatrixModel m(port, 2, 8, 10, 1920);
  assert(patch(m, "{\"ch\":\"out\",\"idx\":0,\"gain\":-6,\"slot\":{\"op\":\"add\",\"type\":\"peq\",\"freq\":50}}").empty());
  m.markSaved();
  const std::string before = m.stateJson();
  port.writes = 0;

  std::string bad = std::string(kHead) + "gain -3 dB\n" + kPeq;
  bad.replace(bad.find("gain=3"), 6, "gain=4");  // the coefficients no longer match
  const Import r = import(m, "out", 0, bad);
  assert(r.status == MATRIX_EDIT_BAD_REQUEST);
  assert(r.errors.size() == 1 && r.errors[0].find("line 4: PEQ deviates") == 0);
  assert(m.stateJson() == before && port.writes == 0 && !m.dirty());
}

static void theChannelsLimitsApply()
{
  CountingPort port;
  MatrixModel m(port, 2, 8, 1, 240);
  std::string two = std::string(kHead) + kPeq + kPeq;
  Import r = import(m, "out", 0, two);
  assert(r.errors.size() == 1 && r.errors[0] == "the filters need 2 biquads, the Channel has 1");
  r = import(m, "out", 0, std::string(kHead) + "delay 10 ms\n");
  assert(r.errors.size() == 1 && r.errors[0] == "line 3: delay 10 ms outside 0 to 5 ms");
  r = import(m, "bus", 1, std::string(kHead) + "delay 1 ms\npolarity inverted\n");
  assert(r.errors.size() == 2 && r.errors[0] == "line 3: an Input channel has no delay");

  r = import(m, "bus", 1, std::string(kHead) + "name Sub\ngain 2 dB\n" + kPeq);
  assert(r.status == MATRIX_EDIT_OK);
  JsonObject b = stateOf(m)["buses"][1];
  assert(std::string(b["name"].as<const char*>()) == "Sub" && b["gain"] == 2 && b["slots"].size() == 1);
}

static void unknownChannelsAreBadRequests()
{
  CountingPort port;
  MatrixModel m(port, 2, 8, 10, 1920);
  Import r = import(m, "out", 8, kHead);
  assert(r.status == MATRIX_EDIT_BAD_REQUEST && r.errors[0] == "no such channel");
  r = import(m, "spdif", 0, kHead);
  assert(r.status == MATRIX_EDIT_BAD_REQUEST && r.errors[0] == "unknown channel kind");
}

// A Link whose Filters and Gain columns hold Output 1 and 2 shares the import; delay stays.
static void theLinkTakesTheLinkedAspects()
{
  CountingPort port;
  MatrixModel m(port, 2, 8, 10, 1920);
  assert(patch(m, "{\"link\":{\"side\":\"out\",\"op\":\"add\"}}").empty());
  for (const char* aspect : { "filters", "gain" })
    for (int ch = 0; ch < 2; ch++)
    {
      const std::string tick = std::string("{\"link\":{\"side\":\"out\",\"i\":0,\"aspect\":\"") + aspect
        + "\",\"ch\":" + std::to_string(ch) + ",\"on\":true}}";
      assert(patch(m, tick.c_str()).empty());
    }

  assert(import(m, "out", 0, std::string(kHead) + "name Left\ngain -2 dB\ndelay 1 ms\n" + kPeq).status == MATRIX_EDIT_OK);
  DynamicJsonDocument st = stateOf(m);
  JsonObject other = st["outs"][1];
  assert(other["slots"].size() == 1 && other["gain"] == -2);
  assert(other["delaySamples"] == 0);  // delay is not linked here
  assert(std::string(other["name"].as<const char*>()) != "Left");
}

static void aPresetConflictRejectsTheImport()
{
  CountingPort port;
  MatrixModel m(port, 2, 8, 10, 1920);
  m.setPreset(1);
  const std::string before = m.stateJson();
  Import r = import(m, "out", 0, std::string(kHead) + kPeq, 0);
  assert(r.status == MATRIX_EDIT_CONFLICT && m.stateJson() == before);
  assert(m.beginPresetSwitch());
  r = import(m, "out", 0, std::string(kHead) + kPeq, 1);
  assert(r.status == MATRIX_EDIT_CONFLICT && m.stateJson() == before);
  m.endPresetSwitch();
  assert(import(m, "out", 0, std::string(kHead) + kPeq, 1).status == MATRIX_EDIT_OK);
}

// Input 3/4 have no gain block (ADR 0007): a file with gain other than 0 dB is rejected as a
// whole, a file of Slots (and a name, and gain 0 dB as an export writes it) is imported.
static void aFilterOnlyInputChannelTakesOnlySlots()
{
  CountingPort port;
  MatrixModel m(port, 4, 8, 10, 1920, 2);
  assert(patch(m, "{\"ch\":\"bus\",\"idx\":2,\"slot\":{\"op\":\"add\",\"type\":\"peq\",\"freq\":50}}").empty());
  m.markSaved();
  const std::string before = m.stateJson();
  port.writes = 0;

  Import r = import(m, "bus", 2, std::string(kHead) + "name Mains\ngain -3 dB\n" + kPeq + kPeq);
  assert(r.status == MATRIX_EDIT_BAD_REQUEST);
  assert(r.errors.size() == 1 && r.errors[0] == "line 4: this Input channel has no gain (only 0 dB)");
  assert(m.stateJson() == before && port.writes == 0 && !m.dirty());

  r = import(m, "bus", 3, std::string(kHead) + "name Mains\n" + kPeq + kPeq);
  assert(r.status == MATRIX_EDIT_OK && r.errors.empty());
  JsonObject b = stateOf(m)["buses"][3];
  assert(std::string(b["name"].as<const char*>()) == "Mains" && b["slots"].size() == 2);
  assert(import(m, "bus", 2, std::string(kHead) + "gain 0 dB\n" + kPeq).status == MATRIX_EDIT_OK);
  assert(stateOf(m)["buses"][2]["slots"].size() == 1);

  // Input 1/2 keep their gain
  assert(import(m, "bus", 1, std::string(kHead) + "gain -3 dB\n").status == MATRIX_EDIT_OK);
  assert(stateOf(m)["buses"][1]["gain"] == -3);
}

int main()
{
  takenNamesAreNumbered();
  numberedNamesFitAndLabelsStay();
  theExampleReplacesAnOutputsFilterRow();
  missingLinesAreNeutralAndTheNameIsKept();
  aRejectedFileChangesAndWritesNothing();
  theChannelsLimitsApply();
  unknownChannelsAreBadRequests();
  theLinkTakesTheLinkedAspects();
  aPresetConflictRejectsTheImport();
  aFilterOnlyInputChannelTakesOnlySlots();
  printf("all tests passed\n");
  return 0;
}
