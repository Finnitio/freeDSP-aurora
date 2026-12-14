#ifndef WIFISIGNAL_H_
#define WIFISIGNAL_H_

#include <stddef.h>
#include <stdio.h>

/*! WiFi signal strength for the serial log and the WiFi dialog. Pure logic, no WiFi
 *  calls, so it can be tested on the host.
 */

#define WIFI_SIGNAL_SIZE 32

/*! Grade of a signal strength in dBm (WiFi.RSSI()). */
static inline const char* wifiSignalGrade( int rssi )
{
  return rssi >= -60 ? "very good" : rssi >= -70 ? "good" : rssi >= -80 ? "weak" : "very weak";
}

/*! Writes e.g. "-67 dBm (good)" to text; "" if the strength is unknown: WiFi.RSSI()
 *  returns 0 when the connection was just lost. */
static inline void wifiSignalText( char* text, size_t size, int rssi )
{
  if( rssi >= 0 )
    snprintf( text, size, "%s", "" );
  else
    snprintf( text, size, "%d dBm (%s)", rssi, wifiSignalGrade( rssi ) );
}

#endif
