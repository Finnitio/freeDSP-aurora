// Host tests for the global master volume of matrix Plugins: the stored value
// read at boot, the range per Plugin, the display text and the debounced
// decision when to store a change.
// Run: SOURCES/WEBAPP/ESP32/test/run.sh (runs all host tests)
// Uses: ArduinoJson
#include <cassert>
#include <cstdio>
#include <cstring>
#include "../aurora/mastervolume.h"

static void missingStoredValueGivesSafeDefault()
{
  assert( parseStoredVolume( nullptr ) == -60.0f );
  assert( parseStoredVolume( "" ) == -60.0f );
}

static void storedValueIsRestored()
{
  assert( parseStoredVolume( "-23.5" ) == -23.5f );
  assert( parseStoredVolume( "-23.5\n" ) == -23.5f );
  assert( parseStoredVolume( "0" ) == 0.0f );
  assert( parseStoredVolume( "-120" ) == -120.0f );
  // the matrix Plugin's MasterVolume reaches +20 dB, so a stored boost survives a reboot
  assert( parseStoredVolume( "10" ) == 10.0f );
  assert( parseStoredVolume( "+10" ) == 10.0f );
  assert( parseStoredVolume( "10.00" ) == 10.0f );  // as writeMasterVolumeFile() stores it
  assert( parseStoredVolume( "20" ) == 20.0f );
}

// A broken file must not come back louder than the default.
static void invalidStoredValueGivesSafeDefault()
{
  assert( parseStoredVolume( "loud" ) == -60.0f );
  assert( parseStoredVolume( "-12dB" ) == -60.0f );
  assert( parseStoredVolume( "20.5" ) == -60.0f );
  assert( parseStoredVolume( "-121" ) == -60.0f );
  assert( parseStoredVolume( "nan" ) == -60.0f );
}

static void changeIsStoredAfterTheDebounce()
{
  MasterVolumeSaver saver( -60.0f );
  assert( !saver.saveDue( 0 ) );
  saver.changed( -40.0f, 1000 );
  assert( !saver.saveDue( 2999 ) );
  assert( saver.saveDue( 3000 ) );
  assert( saver.value() == -40.0f );
  saver.markSaved( -40.0f );
  assert( !saver.saveDue( 10000 ) );
}

// Turning the encoder or dragging the slider stores once, the last value.
static void eachChangeRestartsTheDebounce()
{
  MasterVolumeSaver saver( -60.0f );
  saver.changed( -59.5f, 1000 );
  saver.changed( -59.0f, 2500 );
  saver.changed( -58.5f, 4000 );
  assert( !saver.saveDue( 5999 ) );
  assert( saver.saveDue( 6000 ) );
  assert( saver.value() == -58.5f );
}

static void returningToTheStoredValueStoresNothing()
{
  MasterVolumeSaver saver( -30.0f );
  saver.changed( -29.5f, 1000 );
  saver.changed( -30.0f, 1200 );
  assert( !saver.saveDue( 10000 ) );
}

// A change while the store is under way is stored again afterwards.
static void changeAfterTheValueWasTakenIsStoredToo()
{
  MasterVolumeSaver saver( -60.0f );
  saver.changed( -40.0f, 0 );
  assert( saver.saveDue( 2000 ) );
  float taken = saver.value();
  saver.changed( -35.0f, 2100 );
  saver.markSaved( taken );
  assert( !saver.saveDue( 4099 ) );
  assert( saver.saveDue( 4100 ) );
  assert( saver.value() == -35.0f );
}

static void millisWrapAroundStillStores()
{
  MasterVolumeSaver saver( -60.0f );
  saver.changed( -40.0f, 0xFFFFFF00u );
  assert( !saver.saveDue( 0x00000100u ) );
  assert( saver.saveDue( 0xFFFFFF00u + 2000u ) );
}

// POST /mvol: a value outside -120..max dB, or no number, is refused, never stored.
// The max is +20 dB for the matrix Plugin, 0 dB for legacy Plugins.
static void postedVolumeMustBeInRange()
{
  const float matrixMax = masterVolumeMaxDb( true );
  const float legacyMax = masterVolumeMaxDb( false );
  assert( matrixMax == 20.0f && legacyMax == 0.0f );
  float db = 1.0f;
  assert( parseVolume( "-18.5", db, matrixMax ) && db == -18.5f );
  assert( parseVolume( "0", db, matrixMax ) && db == 0.0f );
  assert( parseVolume( "20", db, matrixMax ) && db == 20.0f );
  assert( parseVolume( "-120", db, matrixMax ) && db == -120.0f );
  assert( parseVolume( "0", db, legacyMax ) && db == 0.0f );
  db = -7.0f;
  assert( !parseVolume( "20.5", db, matrixMax ) );
  assert( !parseVolume( "3", db, legacyMax ) );
  assert( !parseVolume( "-120.5", db, matrixMax ) );
  assert( !parseVolume( "loud", db, matrixMax ) );
  assert( !parseVolume( "", db, matrixMax ) );
  assert( !parseVolume( nullptr, db, matrixMax ) );
  assert( !parseVolume( "nan", db, matrixMax ) );
  assert( db == -7.0f );  // untouched when refused
}

// The OLED shows a boost with its sign and never "-0.0".
static void volumeIsFormattedWithItsSign()
{
  char buf[10];
  formatVolumeDb( 20.0f, buf, sizeof( buf ) );
  assert( strcmp( buf, "+20.0" ) == 0 );
  formatVolumeDb( 0.5f, buf, sizeof( buf ) );
  assert( strcmp( buf, "+0.5" ) == 0 );
  formatVolumeDb( 0.0f, buf, sizeof( buf ) );
  assert( strcmp( buf, "0.0" ) == 0 );
  formatVolumeDb( -0.0f, buf, sizeof( buf ) );
  assert( strcmp( buf, "0.0" ) == 0 );
  formatVolumeDb( -60.0f, buf, sizeof( buf ) );
  assert( strcmp( buf, "-60.0" ) == 0 );
}

int main()
{
  postedVolumeMustBeInRange();
  volumeIsFormattedWithItsSign();
  changeIsStoredAfterTheDebounce();
  eachChangeRestartsTheDebounce();
  returningToTheStoredValueStoresNothing();
  changeAfterTheValueWasTakenIsStoredToo();
  millisWrapAroundStillStores();
  missingStoredValueGivesSafeDefault();
  storedValueIsRestored();
  invalidStoredValueGivesSafeDefault();
  printf( "test_mastervolume: all passed\n" );
  return 0;
}
