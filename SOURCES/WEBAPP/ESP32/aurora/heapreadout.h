#ifndef HEAPREADOUT_H_
#define HEAPREADOUT_H_

#include <stdint.h>
#include <stdio.h>

//==============================================================================
/*! Heap readout for the device heap checks: GET /heap and one Serial line after
 *  each heavy request. Formatting only (into a caller's stack buffer, no heap
 *  allocation), so it can be tested on the host; the caller reads the values
 *  from ESP.getFreeHeap(), ESP.getMinFreeHeap() and ESP.getMaxAllocHeap().
 */
struct HeapStats
{
  uint32_t free;      //!< free heap now
  uint32_t min;       //!< lowest free heap since boot: the peak of the heavy requests
  uint32_t maxalloc;  //!< largest block that can be allocated now
};

//! Enough for every readout below with three 10-digit values.
static const size_t HEAP_READOUT_SIZE = 96;

//! {"free":…,"min":…,"maxalloc":…}
inline void heapJson( char* buf, size_t size, const HeapStats& stats )
{
  snprintf( buf, size, "{\"free\":%lu,\"min\":%lu,\"maxalloc\":%lu}",
            (unsigned long)stats.free, (unsigned long)stats.min, (unsigned long)stats.maxalloc );
}

//! Heap after <request>: free=… min=… maxalloc=…
inline void heapLine( char* buf, size_t size, const char* request, const HeapStats& stats )
{
  snprintf( buf, size, "Heap after %s: free=%lu min=%lu maxalloc=%lu", request,
            (unsigned long)stats.free, (unsigned long)stats.min, (unsigned long)stats.maxalloc );
}

#ifdef ARDUINO
#include <Arduino.h>

inline HeapStats readHeap()
{
  const HeapStats stats = { ESP.getFreeHeap(), ESP.getMinFreeHeap(), ESP.getMaxAllocHeap() };
  return stats;
}

//! Prints "Heap after <request>: …" on Serial. Call it after the heavy work of the request.
inline void logHeap( const char* request )
{
  char line[HEAP_READOUT_SIZE];
  heapLine( line, sizeof( line ), request, readHeap() );
  Serial.println( line );
}
#endif

#endif
