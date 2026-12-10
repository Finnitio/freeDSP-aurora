#ifndef MASTERVOLUME_H_
#define MASTERVOLUME_H_

//==============================================================================
/*! Master volume of a matrix Plugin is global: not part of a Preset, stored in
 *  its own file, restored at boot and left alone by a Preset switch. Its range
 *  reaches +20 dB (the MasterVolume cell of the matrix SigmaStudio project);
 *  legacy Plugins stop at 0 dB. Pure logic, so it can be tested on the host.
 */

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include "matrixmodel.h"  // MATRIX_SAVE_DELAY_MS

#define MASTER_VOLUME_DEFAULT_DB -60.0f
#define MASTER_VOLUME_MIN_DB -120.0f
#define MASTER_VOLUME_MAX_DB 0.0f          // legacy Plugins
#define MATRIX_MASTER_VOLUME_MAX_DB 20.0f  // matrix Plugin

/*! The highest volume the loaded Plugin's DSP program allows. */
inline float masterVolumeMaxDb( bool matrixPlugin )
{
  return matrixPlugin ? MATRIX_MASTER_VOLUME_MAX_DB : MASTER_VOLUME_MAX_DB;
}

//------------------------------------------------------------------------------
/*! A volume as text (stored, or posted to /mvol): true and db set if it is a
 *  number in MASTER_VOLUME_MIN_DB..maxDb, else false and db untouched.
 */
inline bool parseVolume( const char* text, float& db, float maxDb )
{
  if( !text )
    return false;
  char* end;
  const float v = strtof( text, &end );
  if( end == text )
    return false;
  while( isspace( (unsigned char)*end ) )
    end++;
  // the range setMasterVolume() accepts; the comparison is false for NaN
  if( *end != '\0' || !( v >= MASTER_VOLUME_MIN_DB && v <= maxDb ) )
    return false;
  db = v;
  return true;
}

/*! The volume stored as text (only matrix Plugins store it); the safe default
 *  if there is none or it is not a valid volume.
 */
inline float parseStoredVolume( const char* text )
{
  float db = MASTER_VOLUME_DEFAULT_DB;
  parseVolume( text, db, MATRIX_MASTER_VOLUME_MAX_DB );
  return db;
}

/*! The volume for the display, one decimal: "+20.0", "0.0", "-60.0". */
inline void formatVolumeDb( float db, char* buf, size_t len )
{
  if( db == 0.0f )
    db = 0.0f;  // no "-0.0"
  snprintf( buf, len, db > 0.0f ? "+%.1f" : "%.1f", db );
}

//------------------------------------------------------------------------------
/*! Decides when to store the volume: MASTER_VOLUME_SAVE_DELAY_MS after the last
 *  change (like Autosave), and only if it differs from the stored value, so
 *  turning the encoder or dragging the slider does not wear the flash.
 */
#define MASTER_VOLUME_SAVE_DELAY_MS MATRIX_SAVE_DELAY_MS  // like Autosave

class MasterVolumeSaver
{
public:
  explicit MasterVolumeSaver( float storedDb ) : stored_( storedDb ), value_( storedDb ), lastChange_( 0 ) {}

  void changed( float db, uint32_t nowMs )
  {
    value_ = db;
    lastChange_ = nowMs;
  }

  bool saveDue( uint32_t nowMs ) const
  {
    return value_ != stored_ && (uint32_t)( nowMs - lastChange_ ) >= MASTER_VOLUME_SAVE_DELAY_MS;
  }

  /*! The value to store once saveDue(). */
  float value( void ) const { return value_; }

  /*! db is now on flash (the value taken when saveDue(); a later change stays due). */
  void markSaved( float db ) { stored_ = db; }

private:
  float stored_;
  float value_;
  uint32_t lastChange_;
};

#endif
