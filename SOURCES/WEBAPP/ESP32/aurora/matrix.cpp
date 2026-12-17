#include <Arduino.h>
#include <SPIFFS.h>
#include <deque>
#include <memory>
#include <new>
#include <vector>

#include "matrix.h"
#include "matrixmodel.h"
#include "filterfilechannel.h"
#include "mastervolume.h"
#include "adau1452.h"
#include "i2cworker.h"
#include "plugin.h"
#include "addons.h"
#include "presetslots.h"

namespace
{
enum OpType { OP_GAIN, OP_ROUTE, OP_SOURCE, OP_BIQUAD, OP_POLARITY, OP_DELAY, OP_WAIT, OP_SPDIF, OP_ADDON,
              OP_HOLD_START, OP_HOLD_END };

struct Op
{
  OpType type;
  MatrixChannelKind kind;
  int idx;
  double gain;   // OP_GAIN: linear
  uint32_t sel;  // OP_ROUTE: route, OP_SOURCE: source code, OP_BIQUAD: stage, OP_POLARITY: 0/1, OP_DELAY: samples,
                 // OP_WAIT, OP_HOLD_END: ms
  float a[3], b[3];  // OP_BIQUAD
  uint32_t sel2;     // OP_SPDIF: right code (sel = left code)
  MatrixAddOn addOn;  // OP_ADDON
};

/*! In small heap blocks: a whole Preset is some 370 writes, over 20 KB. */
typedef std::deque<Op> OpList;

/*! Collects the model's writes; they are executed after the model call. */
class RecordPort : public MatrixPort
{
public:
  OpList ops;
  void writeGain( MatrixChannelKind kind, int idx, double linear ) override { ops.push_back( { OP_GAIN, kind, idx, linear, 0, {}, {} } ); }
  void writeRoute( int out, int route ) override { ops.push_back( { OP_ROUTE, MATRIX_OUT, out, 0.0, (uint32_t)route, {}, {} } ); }
  void writeSource( int bus, uint32_t sel ) override { ops.push_back( { OP_SOURCE, MATRIX_BUS, bus, 0.0, sel, {}, {} } ); }
  void writePolarity( int out, bool invert ) override { ops.push_back( { OP_POLARITY, MATRIX_OUT, out, 0.0, invert ? 1u : 0u, {}, {} } ); }
  void writeDelay( int out, int samples ) override { ops.push_back( { OP_DELAY, MATRIX_OUT, out, 0.0, (uint32_t)samples, {}, {} } ); }
  void waitMs( int ms ) override { ops.push_back( { OP_WAIT, MATRIX_OUT, 0, 0.0, (uint32_t)ms, {}, {} } ); }
  void startHold( void ) override { ops.push_back( { OP_HOLD_START, MATRIX_OUT, 0, 0.0, 0, {}, {} } ); }
  void endHold( int ms ) override { ops.push_back( { OP_HOLD_END, MATRIX_OUT, 0, 0.0, (uint32_t)ms, {}, {} } ); }
  void writeSpdifOut( uint32_t left, uint32_t right ) override { ops.push_back( { OP_SPDIF, MATRIX_OUT, 0, 0.0, left, {}, {}, right } ); }
  void writeAddOn( const MatrixAddOn& cfg ) override { ops.push_back( { OP_ADDON, MATRIX_OUT, 0, 0.0, 0, {}, {}, 0, cfg } ); }
  void writeBiquad( MatrixChannelKind kind, int idx, int stage, const float a[3], const float b[3] ) override
  {
    Op op = { OP_BIQUAD, kind, idx, 0.0, (uint32_t)stage, {}, {}, 0 };
    memcpy( op.a, a, sizeof( op.a ) );
    memcpy( op.b, b, sizeof( op.b ) );
    ops.push_back( op );
  }
};

RecordPort port;
MatrixModel* model = NULL;
SemaphoreHandle_t modelMutex = NULL;  // the model is used by the web task, the worker and loop()
bool keepStored = false;              // its file failed to load: never overwrite it with defaults
MasterVolumeSaver* volumeSaver = NULL;  // under modelMutex too: changed on the worker, stored from loop()
// Preset names of the slots as in their files, for the GET /preset list and the display;
// the active slot's name comes from the model once a Preset has been loaded. Under modelMutex.
std::string storedNames[NUMPRESETS];
bool presetLoaded = false;

const char* const MASTER_VOLUME_FILE = "/mastervol.txt";
const char* const OUT_OF_MEMORY = "not enough memory";
const uint32_t SAVE_RETRY_MS = 5000;  // Autosave that ran out of memory

void logOutOfMemory( const char* what )
{
  Serial.print( F("[ERROR] matrix: not enough memory: ") );
  Serial.println( what );
}

class ModelLock
{
public:
  ModelLock( void ) { xSemaphoreTake( modelMutex, portMAX_DELAY ); }
  ~ModelLock( void ) { xSemaphoreGive( modelMutex ); }
};

void writeWord( uint16_t addr, uint32_t w )
{
  byte val[4] = { (byte)( w >> 24 ), (byte)( w >> 16 ), (byte)( w >> 8 ), (byte)w };
  ADAU1452_WRITE_BLOCK( addr, val, 4 );
}

void execOps( const OpList& ops )
{
  uint32_t holdStart = 0;  // millis() of the last OP_HOLD_START
  for( size_t ii = 0; ii < ops.size(); ii++ )
  {
    const Op& op = ops[ii];
    if( op.type == OP_GAIN )
      writeWord( op.kind == MATRIX_BUS ? matrixMeta.busgain[op.idx] : matrixMeta.outgain[op.idx], convertTo824( op.gain ) );
    else if( op.type == OP_ROUTE )
      writeWord( matrixMeta.outroute[op.idx], op.sel );
    else if( op.type == OP_WAIT )
      vTaskDelay( pdMS_TO_TICKS( op.sel ) );  // runs on the I2C worker, never in a web handler
    else if( op.type == OP_HOLD_START )
      holdStart = millis();
    else if( op.type == OP_HOLD_END )
    {
      const uint32_t held = millis() - holdStart;
      if( held < op.sel )
        vTaskDelay( pdMS_TO_TICKS( op.sel - held ) );
      else
        Serial.printf( "[WARN] matrix: dip write took %u ms, longer than the %u ms hold\n", (unsigned)held, (unsigned)op.sel );
    }
    else if( op.type == OP_POLARITY )
      writeWord( matrixMeta.outpol[op.idx], op.sel );
    else if( op.type == OP_DELAY )
      writeWord( matrixMeta.outdly[op.idx], op.sel );
    else if( op.type == OP_SPDIF )
    {
      spdifOutput.selectionLeft = op.sel;
      spdifOutput.selectionRight = op.sel2;
      setSpdifOutputRouting();
    }
    else if( op.type == OP_ADDON )
      writeAddOnBConfig( op.addOn.addr, op.addOn.reg, op.addOn.data );
    else if( op.type == OP_BIQUAD )
    {
      const uint16_t* base = ( op.kind == MATRIX_BUS ? matrixMeta.busbiquad : matrixMeta.outbiquad );
      const uint16_t addr = base ? base[op.idx * matrixMeta.nbiquad + op.sel] : 0;
      static bool warned = false;
      if( addr == 0 )  // plugin.ini has no (or a short) biquad table: never write to address 0
      {
        if( !warned )
        {
          warned = true;
          Serial.println( F("[ERROR] matrix: plugin.ini has no biquad address, skipping biquad writes") );
        }
      }
      else
        writeBiquad( addr, op.a, op.b );
    }
    else
    {
      paramInputs[op.idx].sel = op.sel;
      setInput( op.idx );
    }
  }
}

String presetFile( uint8_t preset )
{
  return String( matrixPresetFileName( preset ).c_str() );
}

std::string readPresetFile( uint8_t preset )
{
  std::string json;
  File f = SPIFFS.open( presetFile( preset ), "r" );
  if( f )
  {
    json.resize( f.size() );
    f.read( (uint8_t*)&json[0], json.size() );
    f.close();
  }
  return json;
}

void writePresetFile( uint8_t preset, const std::string& json )
{
  File f = SPIFFS.open( presetFile( preset ), "w" );
  if( !f )
  {
    Serial.println( F("[ERROR] matrix: cannot write preset file") );
    return;
  }
  f.write( (const uint8_t*)json.data(), json.size() );
  f.close();
}
/*! Add-on B config of a Preset from /addoncfg.00N; not set without Add-on B or a (whole) file. */
MatrixAddOn readAddOnFile( uint8_t preset )
{
  MatrixAddOn cfg = MatrixAddOn();
  if( Settings.addonid != ADDON_B || preset >= MAX_NUM_PRESETS )
    return cfg;
  File f = SPIFFS.open( presetAddonCfgFile[preset], "r" );
  if( !f )
    return cfg;
  uint8_t v[3];
  if( f.read( v, 3 ) == 3 )
    cfg = { true, v[0], v[1], v[2] };
  f.close();
  return cfg;
}

void writeAddOnFile( uint8_t preset, const MatrixAddOn& cfg )
{
  if( !cfg.set )
    return;
  File f = SPIFFS.open( presetAddonCfgFile[preset], "w" );
  if( !f )
  {
    Serial.println( F("[ERROR] matrix: cannot write add-on config file") );
    return;
  }
  const uint8_t v[3] = { cfg.addr, cfg.reg, cfg.data };
  f.write( v, 3 );
  f.close();
}

/*! Autosave of a Preset: the matrix file and, with Add-on B, its config. */
void savePreset( uint8_t preset, const std::string& json, const MatrixAddOn& addOn )
{
  writePresetFile( preset, json );
  writeAddOnFile( preset, addOn );
}

float readMasterVolumeFile( void )
{
  File f = SPIFFS.open( MASTER_VOLUME_FILE, "r" );
  if( !f )
    return parseStoredVolume( NULL );
  String text = f.readString();
  f.close();
  return parseStoredVolume( text.c_str() );
}

void writeMasterVolumeFile( float db )
{
  File f = SPIFFS.open( MASTER_VOLUME_FILE, "w" );
  if( !f )
  {
    Serial.println( F("[ERROR] matrix: cannot write master volume file") );
    return;
  }
  f.print( String( db, 2 ) );
  f.close();
}
}  // namespace

bool isMatrixPlugin( void )
{
  return pluginKind == "matrix";
}

void matrixInit( void )
{
  if( !isMatrixPlugin() )
    return;
  modelMutex = xSemaphoreCreateMutex();
  model = new MatrixModel( port, matrixMeta.nbus, matrixMeta.nout, matrixMeta.nbiquad, matrixMeta.maxdly,
                           matrixMeta.nbusgain );
  masterVolume.val = readMasterVolumeFile();
  volumeSaver = new MasterVolumeSaver( masterVolume.val );
  for( uint8_t ii = 0; ii < NUMPRESETS; ii++ )  // no lock needed yet: nothing else uses the model
  {
    try
    {
      std::string json = readPresetFile( ii );
      MatrixModel::ParsedPreset file;
      if( !json.empty() && model->parsePreset( &json[0], file ).empty() )
        storedNames[ii] = file.name;
    }
    catch( const std::bad_alloc& )
    {
      logOutOfMemory( "reading a Preset name" );
    }
  }
}

std::string matrixPresetName( uint8_t preset )
{
  if( !model || preset >= NUMPRESETS )
    return "";
  ModelLock lock;
  if( presetLoaded && preset == model->preset() )
    return model->presetName();
  return storedNames[preset];
}

void matrixMasterVolumeChanged( void )
{
  if( !volumeSaver )
    return;
  ModelLock lock;
  volumeSaver->changed( masterVolume.val, millis() );
}

bool matrixBeginPresetSwitch( void )
{
  if( !model )
    return true;
  ModelLock lock;
  return model->beginPresetSwitch();
}

void matrixEndPresetSwitch( void )
{
  if( !model )
    return;
  ModelLock lock;
  model->endPresetSwitch();
}

std::string matrixCoeffs( const char* ch, int idx )
{
  if( !model )
    return "";
  ModelLock lock;
  return model->coeffsJson( ch, idx );
}

std::string matrixFilterFile( const char* ch, int idx )
{
  MatrixChannelKind kind;
  if( !model || !parseChannelKind( ch, kind ) )
    return "";
  FilterFileRow row;
  {
    ModelLock lock;  // only the copy of the row: the formatting runs without the lock
    if( !model->filterRow( ch, idx, row ) )
      return "";
  }
  return writeExportedFilterFile( row, kind == MATRIX_BUS );
}

void matrixWriteBaseline( void )
{
  if( !model )
    return;
  OpList ops;
  {
    ModelLock lock;
    port.ops.clear();
    model->writeBaseline();  // the DSP program was just loaded: write everything, not the difference
    ops.swap( port.ops );
    if( Settings.addonid == ADDON_B )  // updateAddOn() wrote it before the DSP program upload
      model->setAddOn( { true, currentAddOnCfg[0], currentAddOnCfg[1], currentAddOnCfg[2] } );
  }
  execOps( ops );
}

void matrixLoadPreset( bool dip )
{
  if( !model )
    return;

  // parsed before the lock (it does not touch the model), in place; the text is freed before
  // the old Preset's is built
  MatrixModel::ParsedPreset file;
  std::string err = "no preset file";
  bool stored = false;
  try
  {
    std::string json = readPresetFile( currentPreset );
    stored = !json.empty();
    if( stored )
      err = model->parsePreset( &json[0], file );
  }
  catch( const std::bad_alloc& )
  {
    stored = true;  // a missing file needs no memory
    err = OUT_OF_MEMORY;
  }

  const MatrixAddOn addOn = readAddOnFile( currentPreset );  // not set: keep the current config

  OpList ops;
  std::string oldJson;  // changes of the previous Preset that Autosave has not stored yet
  MatrixAddOn oldAddOn;
  uint8_t oldPreset;
  {
    ModelLock lock;
    oldPreset = model->preset();
    if( presetLoaded && !keepStored )  // its name as it is (or is about to be) in its file
      storedNames[oldPreset] = model->presetName();
    if( model->dirty() && !keepStored )
    {
      try
      {
        oldJson = model->savePreset();
        oldAddOn = model->addOn();
      }
      catch( const std::bad_alloc& )
      {
        logOutOfMemory( "the last changes of the previous Preset are lost" );
      }
    }
    port.ops.clear();
    // only the difference, inside the shared ramp; a failed load writes nothing
    keepStored = false;
    if( err.empty() )
      model->switchPreset( file, &addOn, dip );
    else
    {
      Serial.print( F("matrix: using defaults: ") );
      Serial.println( err.c_str() );
      model->switchToDefaults( &addOn, dip );
      keepStored = stored;  // an existing file stays as it is; edits are not autosaved
    }
    model->setPreset( currentPreset );
    presetLoaded = true;
    ops.swap( port.ops );
  }
  if( !oldJson.empty() )
    savePreset( oldPreset, oldJson, oldAddOn );
  execOps( ops );
}

/*! Runs one model edit under the lock and posts its DSP writes to the worker. reply (optional)
 *  receives the new state. It is built before the post, so that running out of memory undoes the
 *  edit like a refused post does ("busy"): the page takes both for an edit that did not happen.
 *  wholePreset: the edit replaced the whole active Preset, so it is valid now and Autosave may
 *  overwrite its file.
 *  i2cPost() does not block, so the post stays under the lock: a refused post is undone
 *  before anyone else sees the model, and posts keep the order of the model changes. */
template<typename Edit>
static MatrixEditResult editAndPost( Edit edit, std::string* reply, bool wholePreset = false )
{
  ModelLock lock;
  port.ops.clear();
  MatrixEditResult result = edit();
  if( !result.ok() )
    return result;
  OpList ops;
  ops.swap( port.ops );
  const char* refused = NULL;
  try
  {
    if( reply )
      *reply = model->stateJson();
    if( !ops.empty() && !i2cPost( [ops]() { execOps( ops ); } ) )
      refused = "busy";
  }
  catch( const std::bad_alloc& )
  {
    refused = OUT_OF_MEMORY;
  }
  if( refused )
  {
    model->undo();
    return { MATRIX_EDIT_BUSY, refused };
  }
  if( wholePreset )
    keepStored = false;
  return result;
}

MatrixEditResult matrixApply( JsonObject patch, std::string& state )
{
  if( !model )
    return { MATRIX_EDIT_BAD_REQUEST, "not a matrix plugin" };
  return editAndPost( [&]() { return model->apply( patch, millis() ); }, &state );
}

MatrixEditResult matrixImport( char* json, int preset )
{
  if( !model )
    return { MATRIX_EDIT_BAD_REQUEST, "not a matrix plugin" };
  // The costly parse needs no lock: the worker and loop() go on meanwhile.
  MatrixModel::ParsedPreset file;
  try
  {
    const std::string reason = model->parsePreset( json, file );
    if( !reason.empty() )
      return { MATRIX_EDIT_BAD_REQUEST, reason };
  }
  catch( const std::bad_alloc& )
  {
    return { MATRIX_EDIT_BUSY, OUT_OF_MEMORY };
  }
  if( Settings.addonid != ADDON_B )
    file.addOn = MatrixAddOn();  // no SPDIF mux to write the file's config to
  return editAndPost( [&]() { return model->importPreset( file, preset, millis() ); }, NULL, true );
}

MatrixEditResult matrixClear( int preset, std::string& state )
{
  if( !model )
    return { MATRIX_EDIT_BAD_REQUEST, "not a matrix plugin" };
  return editAndPost( [&]() { return model->clearPreset( preset, millis() ); }, &state, true );
}

MatrixEditResult matrixImportFilterFile( const char* ch, int idx, int preset, const char* text, size_t len,
                                         std::vector<std::string>& errors, std::string& state )
{
  errors.clear();
  if( !model )
  {
    errors.assign( 1, "not a matrix plugin" );
    return { MATRIX_EDIT_BAD_REQUEST, errors[0] };
  }
  // The costly check needs no lock (it reads only the model's fixed limits): the worker and
  // loop() go on meanwhile.
  FilterFileRow row;
  if( parseFilterFileFor( *model, ch, idx, text, len, row, errors ) != MATRIX_EDIT_OK )
    return { MATRIX_EDIT_BAD_REQUEST, errors.empty() ? "" : errors[0] };
  const MatrixEditResult result = editAndPost( [&]() { return applyFilterFile( *model, ch, idx, preset, row, millis() ); },
                                               &state );
  if( !result.ok() )
    errors.assign( 1, result.reason );
  return result;
}

std::string matrixPresetJson( void )
{
  if( !model )
    return "";
  try
  {
    ModelLock lock;
    return model->savePreset();
  }
  catch( const std::bad_alloc& )
  {
    logOutOfMemory( "Preset export" );
    return "";
  }
}

MatrixEditResult matrixSetAddOn( uint8_t addr, uint8_t reg, uint8_t data )
{
  if( !model )
    return { MATRIX_EDIT_BAD_REQUEST, "not a matrix plugin" };
  StaticJsonDocument<128> doc;
  JsonObject patch = doc.to<JsonObject>();
  patch["ch"] = "addon";
  JsonArray i2c = patch.createNestedArray( "i2c" );
  i2c.add( addr );
  i2c.add( reg );
  i2c.add( data );
  std::string state;
  return matrixApply( patch, state );
}

std::string matrixState( void )
{
  if( !model )
    return "{}";
  try
  {
    ModelLock lock;
    return model->stateJson();
  }
  catch( const std::bad_alloc& )
  {
    logOutOfMemory( "matrix state" );
    return "";
  }
}

void matrixLoop( void )
{
  if( !model )
    return;
  ModelLock lock;
  if( volumeSaver->saveDue( millis() ) )
  {
    float db = volumeSaver->value();
    if( i2cPost( [db]() { writeMasterVolumeFile( db ); } ) )
      volumeSaver->markSaved( db );
  }
  if( keepStored || !model->saveDue( millis() ) )
    return;
  static bool failed = false;
  static uint32_t failedAt = 0;
  if( failed && (uint32_t)( millis() - failedAt ) < SAVE_RETRY_MS )
    return;
  failed = false;
  try
  {
    // shared: i2cPost() copies the job, and the text of a full Preset is 35 KB and more
    const std::shared_ptr<std::string> json = std::make_shared<std::string>( model->savePreset() );
    int preset = model->preset();
    MatrixAddOn addOn = model->addOn();
    // only a queued save counts as saved; otherwise it is retried on the next call
    if( i2cPost( [json, preset, addOn]() { savePreset( preset, *json, addOn ); } ) )
      model->markSaved();
  }
  catch( const std::bad_alloc& )
  {
    logOutOfMemory( "Autosave, trying again" );
    failed = true;
    failedAt = millis();
  }
}
