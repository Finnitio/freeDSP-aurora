// Host tests for the WiFi signal strength text (wifisignal.h).
// Run: SOURCES/WEBAPP/ESP32/test/run.sh (runs all host tests)
#include <cassert>
#include <cstdio>
#include <string>
#include "../aurora/wifisignal.h"

static std::string text(int rssi)
{
  char buf[WIFI_SIGNAL_SIZE];
  wifiSignalText(buf, sizeof(buf), rssi);
  return buf;
}

int main()
{
  assert(text(-30) == "-30 dBm (very good)" && text(-60) == "-60 dBm (very good)");
  assert(text(-61) == "-61 dBm (good)" && text(-70) == "-70 dBm (good)");
  assert(text(-71) == "-71 dBm (weak)" && text(-80) == "-80 dBm (weak)");
  assert(text(-81) == "-81 dBm (very weak)" && text(-128) == "-128 dBm (very weak)");
  assert(text(0) == "");  // unknown
  printf("all tests passed\n");
}
