// Host tests for the heap readout (GET /heap and the Serial heap lines).
// Run: SOURCES/WEBAPP/ESP32/test/run.sh (runs all host tests)
#include <cassert>
#include <cstdio>
#include <cstring>
#include "../aurora/heapreadout.h"

static void jsonHasTheThreeValues()
{
  char buf[HEAP_READOUT_SIZE];
  const HeapStats stats = { 123456, 45678, 110580 };
  heapJson( buf, sizeof( buf ), stats );
  assert( strcmp( buf, "{\"free\":123456,\"min\":45678,\"maxalloc\":110580}" ) == 0 );
}

// One line per heavy request, read on the Serial monitor during the device heap checks.
static void serialLineNamesTheRequest()
{
  char buf[HEAP_READOUT_SIZE];
  const HeapStats stats = { 123456, 45678, 110580 };
  heapLine( buf, sizeof( buf ), "GET /matrix", stats );
  assert( strcmp( buf, "Heap after GET /matrix: free=123456 min=45678 maxalloc=110580" ) == 0 );
}

// The buffer size holds the largest values with the longest request name used.
static void largestValuesFit()
{
  char buf[HEAP_READOUT_SIZE];
  const HeapStats stats = { 4294967295u, 4294967295u, 4294967295u };
  heapJson( buf, sizeof( buf ), stats );
  assert( strcmp( buf, "{\"free\":4294967295,\"min\":4294967295,\"maxalloc\":4294967295}" ) == 0 );
  heapLine( buf, sizeof( buf ), "POST /matrix/filterfile", stats );
  assert( strcmp( buf, "Heap after POST /matrix/filterfile: free=4294967295 min=4294967295 maxalloc=4294967295" ) == 0 );
}

int main()
{
  jsonHasTheThreeValues();
  serialLineNamesTheRequest();
  largestValuesFit();
  printf( "test_heapreadout: all tests passed\n" );
  return 0;
}
