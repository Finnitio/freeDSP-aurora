#include <Arduino.h>
#include <WiFi.h>
#include <ESPAsyncWebServer.h>
#include <AsyncJson.h>
#include <SPIFFS.h>
#include <Update.h>
#include <ArduinoJson.h>

#include "plugin.h"
#include "web.h"
#include "webota.h"
#include "fallback.h"
#include "adau1452.h"
#include "AK4458.h"
#include "AK5558.h"
#include "settings.h"
#include "addons.h"
#include "display.h"
#include "channelnames.h"
#include "inputrouting.h"
#include "hwconfig.h"
#include "plugin.h"
#include "inputrouting.h"
#include "i2cworker.h"
#include "presetslots.h"
#include "bodybuffer.h"
#include "matrixlimits.h"
#include "apconfig.h"
#include "wifisignal.h"
#include "matrix.h"
#include "matrixpage.h"
#include "filterfile.h"
#include "mastervolume.h"
#include "heapreadout.h"

#if HAVE_DISPLAY
extern Display myDisplay;
#endif
extern void updateUI(void);
extern void applyPresetSwitch( uint8_t preset, bool redraw, bool dip );
extern volatile bool apOpenFallback;
extern volatile bool apUp;
extern const char* apPasswordError;

extern String sourceNames[kNumSourceNames];

static const size_t BODY_MAX_SIZE = 4096;

AsyncWebServer server( 80 );
uint8_t currentFirUploadIdx = 0;
File fileUpload;

//==============================================================================
/*! Converts a uint32 to a hex string with leading 0x
 *
 * \param uintval Value to be converted
 * \return Hex string
 */
String uinttohexstring( uint32_t uintval )
{
  String str = String(F("0x"));
  for( int ii = 0; ii < 4; ii++ )
  {
    uint8_t val = (uintval>>(24-ii*8)) & 0xFF;
    if( val < 0x10 )
      str = str + String(F("0")) + String( val, HEX );
    else
      str = str + String( val, HEX );
  }
  return str;
}


//==============================================================================
/*! Handles the GET request for Input selection
 *
 */
void handleGetInputJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /input"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();

  JsonVariant& jsonResponse = response->getRoot();
  jsonResponse["chn0"] = paramInputs[0].sel;
  jsonResponse["chn1"] = paramInputs[1].sel;
  jsonResponse["chn2"] = paramInputs[2].sel;
  jsonResponse["chn3"] = paramInputs[3].sel;
  jsonResponse["chn4"] = paramInputs[4].sel;
  jsonResponse["chn5"] = paramInputs[5].sel;
  jsonResponse["chn6"] = paramInputs[6].sel;
  jsonResponse["chn7"] = paramInputs[7].sel;

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for High Pass parameter
 *
 */
void handleGetHpJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /hp"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();

  if( request->hasParam( "idx" ) )
  {
    AsyncWebParameter* idx = request->getParam(0);
    int offset = idx->value().toInt();
    JsonVariant& jsonResponse = response->getRoot();
    jsonResponse["typ"] = paramHP[offset].typ;
    jsonResponse["fc"] = paramHP[offset].fc;
    if( paramHP[offset].bypass )
      jsonResponse["bypass"] = String( "1" );
    else
      jsonResponse["bypass"] = String( "0" );
  }
  else
    Serial.println(F("[ERROR] handleGetHpJson(): No id param"));

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for Low Shelving parameter
 *
 */
void handleGetLshelvJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /lshelv"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();

  if( request->hasParam( "idx" ) )
  {
    AsyncWebParameter* idx = request->getParam(0);
    int offset = idx->value().toInt();
    JsonVariant& jsonResponse = response->getRoot();
    jsonResponse["gain"] = paramLshelv[offset].gain;
    jsonResponse["fc"] = paramLshelv[offset].fc;
    jsonResponse["slope"] = paramLshelv[offset].slope;
    if( paramLshelv[offset].bypass )
      jsonResponse["bypass"] = String( "1" );
    else
      jsonResponse["bypass"] = String( "0" );
  }
  else
    Serial.println(F("[ERROR] handleGetLshelvJson(): No id param"));

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for PEQ parameter
 *
 */
void handleGetPeqJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /peq"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();

  if(request->hasParam("idx"))
  {
    AsyncWebParameter* idx = request->getParam(0);
    int offset = idx->value().toInt();
    JsonVariant& jsonResponse = response->getRoot();
    jsonResponse["gain"] = paramPeq[offset].gain;
    jsonResponse["fc"] = paramPeq[offset].fc;
    jsonResponse["Q"] = paramPeq[offset].Q;
    if( paramPeq[offset].bypass )
      jsonResponse["bypass"] = String(F("1"));
    else
      jsonResponse["bypass"] = String(F("0"));
  }
  else
    Serial.println(F("[ERROR] handleGetPeqJson(): No id param"));

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for PeqBank parameter
 *
 */
void handleGetPeqBankJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /peqbank"));
  #endif

  if(request->hasParam("idx"))
  {
    AsyncWebParameter* idx = request->getParam(0);
    int offset = idx->value().toInt();
    int numBands = paramPeqBank[offset].numBands;

    // Build the JSON response manually. Via ArduinoJson it did not work somehow.
    String array("{");
    if(paramPeqBank[offset].numBands > 0)
    {
      array += String(F("\"fc\":["));
      for(int ii = 0; ii < numBands - 1; ii++)
        array += String(F("\"")) + String(paramPeqBank[offset].fc[ii]) + String(F("\","));
      array += String(F("\"")) + String(paramPeqBank[offset].fc[numBands - 1]);
      array += String(F("\"],"));

      array += String(F("\"Q\":["));
      for(int ii = 0; ii < numBands - 1; ii++)
        array += String(F("\"")) + String(paramPeqBank[offset].Q[ii]) + String(F("\","));
      array += String(F("\"")) + String(paramPeqBank[offset].Q[numBands - 1]);
      array += String(F("\"],"));

      array += String(F("\"V0\":["));
      for(int ii = 0; ii < numBands - 1; ii++)
        array += String(F("\"")) + String(paramPeqBank[offset].gain[ii]) + String(F("\","));
      array += String(F("\"")) + String(paramPeqBank[offset].gain[numBands - 1]);
      array += String(F("\"],"));

      array += String(F("\"bypass\":["));
      for(int ii = 0; ii < numBands - 1; ii++)
      {
        if(paramPeqBank[offset].bypass[ii])
          array += String(F("\"1\","));
        else
          array += String(F("\"0\","));
      }
      if(paramPeqBank[offset].bypass[numBands - 1])
        array += String(F("\"1\""));
      else
        array += String(F("\"0\""));
      array += String(F("]"));
    }
    array += String("}");
    request->send(200, F("text/plain"), array);
  }
  else
  {
    Serial.println(F("[ERROR] handleGetPeqBankJson(): No id param"));
    request->send(400, F("text/plain"), F("Error params"));
  }
}

//==============================================================================
/*! Handles the GET request for High Shelving parameter
 *
 */
void handleGetHshelvJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /hshelv"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();

  if(request->hasParam("idx"))
  {
    AsyncWebParameter* idx = request->getParam(0);
    int offset = idx->value().toInt();
    JsonVariant& jsonResponse = response->getRoot();
    jsonResponse["gain"] = paramHshelv[offset].gain;
    jsonResponse["fc"] = paramHshelv[offset].fc;
    jsonResponse["slope"] = paramHshelv[offset].slope;
    if( paramHshelv[offset].bypass )
      jsonResponse["bypass"] = String( "1" );
    else
      jsonResponse["bypass"] = String( "0" );
  }
  else
    Serial.println(F("[ERROR] handleGetHshelvJson(): No id param"));

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for Low Pass parameter
 *
 */
void handleGetLpJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /lp"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();

  if(request->hasParam("idx"))
  {
    AsyncWebParameter* idx = request->getParam(0);
    int offset = idx->value().toInt();
    JsonVariant& jsonResponse = response->getRoot();
    jsonResponse["typ"] = paramLP[offset].typ;
    jsonResponse["fc"] = paramLP[offset].fc;
    if( paramLP[offset].bypass )
      jsonResponse["bypass"] = String( "1" );
    else
      jsonResponse["bypass"] = String( "0" );
  }
  else
    Serial.println(F("[ERROR] handleGetLpJson(): No id param"));

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for Allpass parameter
 *
 */
void handleGetPhaseJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /phase"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();

  if(request->hasParam("idx"))
  {
    AsyncWebParameter* idx = request->getParam(0);
    int offset = idx->value().toInt();
    JsonVariant& jsonResponse = response->getRoot();
    jsonResponse["Q"] = paramPhase[offset].Q;
    jsonResponse["fc"] = paramPhase[offset].fc;
    if( paramPhase[offset].inv )
      jsonResponse["inv"] = String(F("1"));
    else
      jsonResponse["inv"] = String(F("0"));

    if( paramPhase[offset].bypass )
      jsonResponse["bypass"] = String(F("1"));
    else
      jsonResponse["bypass"] = String(F("0"));
  }
  else
    Serial.println(F("[ERROR] handleGetPhaseJson(): No id param"));

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for Delay parameter
 *
 */
void handleGetDelayJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /delay"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();

  if(request->hasParam("idx"))
  {
    AsyncWebParameter* idx = request->getParam(0);
    int offset = idx->value().toInt();
    JsonVariant& jsonResponse = response->getRoot();
    jsonResponse["dly"] = paramDelay[offset].delay;
    if( paramDelay[offset].bypass )
      jsonResponse["bypass"] = String(F("1"));
    else
      jsonResponse["bypass"] = String(F("0"));
  }
  else
    Serial.println(F("[ERROR] handleGetDelayJson(): No id param"));

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for Gain parameter
 *
 */
void handleGetGainJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /gain"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();

  if(request->hasParam("idx"))
  {
    AsyncWebParameter* idx = request->getParam(0);
    int offset = idx->value().toInt();
    JsonVariant& jsonResponse = response->getRoot();
    jsonResponse["gain"] = paramGain[offset].gain;
    if( paramGain[offset].mute == true )
      jsonResponse["mute"] = String(F("1"));
    else
      jsonResponse["mute"] = String(F("0"));
  }
  else
    Serial.println(F("[ERROR] handleGetGainJson(): No id param"));

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for crossover parameters
 *
 */
void handleGetXoJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /xo"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();

  if(request->hasParam("idx"))
  {
    AsyncWebParameter* idx = request->getParam(0);
    int offset = idx->value().toInt();
    JsonVariant& jsonResponse = response->getRoot();
    jsonResponse["lp_typ"] = paramCrossover[offset].lp_typ;
    jsonResponse["lp_fc"] = paramCrossover[offset].lp_fc;
    if( paramCrossover[offset].lp_bypass )
      jsonResponse["lp_bypass"] = String(F("1"));
    else
      jsonResponse["lp_bypass"] = String(F("0"));
    jsonResponse["hp_typ"] = paramCrossover[offset].hp_typ;
    jsonResponse["hp_fc"] = paramCrossover[offset].hp_fc;
    if( paramCrossover[offset].hp_bypass )
      jsonResponse["hp_bypass"] = String(F("1"));
    else
      jsonResponse["hp_bypass"] = String(F("0"));
  }
  else
    Serial.println(F("[ERROR] handleGetXoJson(): No id param"));

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for a FIR impulse response
 *
 */
void handleGetFirJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /fir"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();

  if(request->hasParam("idx"))
  {
    AsyncWebParameter* idx = request->getParam(0);
    int offset = idx->value().toInt();
    JsonVariant& jsonResponse = response->getRoot();

    if( paramFir[offset].bypass )
      jsonResponse["bypass"] = String(F("1"));
    else
      jsonResponse["bypass"] = String(F("0"));
  }
  else
    Serial.println(F("[ERROR] handleGetFirJson(): No id param"));

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for Master Volume parameter
 *
 */
void handleGetMasterVolumeJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /mvol"));
  #endif
  AsyncJsonResponse* response = new AsyncJsonResponse();
  JsonVariant& jsonResponse = response->getRoot();
  jsonResponse["vol"] = masterVolume.val;
  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for Preset selection
 *
 */
void handleGetPresetJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /preset"));
  #endif
  AsyncJsonResponse* response = new AsyncJsonResponse();
  auto exists = []( const std::string& path ) { return SPIFFS.exists( path.c_str() ); };
  if( isMatrixPlugin() )
    presetSlotsJson( response->getRoot(), currentPreset, exists, matrixPresetName );
  else
    presetSlotsJson( response->getRoot(), currentPreset, exists );
  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for device configuration
 *
 */
void handleGetConfigJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /config"));
  #endif
  AsyncJsonResponse* response = new AsyncJsonResponse();
  JsonVariant& jsonResponse = response->getRoot();

  jsonResponse["aid"] = Settings.addonid;
  jsonResponse["vpot"] = Settings.vpot;
  jsonResponse["fw"] = VERSION_STR;
  jsonResponse["plugin"] = pluginVersion; 
  jsonResponse["ip"] = WiFi.localIP().toString();
  jsonResponse["pre"] = currentPreset;

  if( Settings.addonid == ADDON_B )
  {
    jsonResponse["addcfg"] = currentAddOnCfg[2];
  }
  else
    jsonResponse["addcfg"] = 0;

  jsonResponse["adcsum"] = Settings.adcsum;

  if(currentPlugInName == String(F("stereoforever")) || currentPlugInName == String(F("The Room")))
    jsonResponse["vinputs"] = true;
  else
    jsonResponse["vinputs"] = false;

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for device configuration
 *
 */
void handleGetAddonConfigJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /addoncfg"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();
  JsonVariant& jsonResponse = response->getRoot();

  if( Settings.addonid == ADDON_B )
  {
    jsonResponse["addcfg"] = currentAddOnCfg[2];
  }
  else
    jsonResponse["addcfg"] = 0;

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for bypass status of all dsp blocks
 *
 */
String handleGetAllBypJson( void )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /allbyp"));
  #endif

  // Build the JSON response manually. Via ArduinoJson it did not work somehow.
  String array( "{\"byp\":[" );
  for( int ii = 0; ii < numHPs; ii++ )
  {
    array += String("{\"name\":\"hp") + String(ii) + String("\",\"val\":");

    if( paramHP[ii].bypass )
      array += String( "1}" );
    else
      array += String( "0}" );

    array += String( "," );
  }
  for( int ii = 0; ii < numLShelvs; ii++ )
  {
    array += String("{\"name\":\"ls") + String(ii) + String("\",\"val\":");

    if( paramLshelv[ii].bypass )
      array += String( "1}" );
    else
      array += String( "0}" );

    array += String( "," );
  }
  for( int ii = 0; ii < numPeqBanks; ii++ )
  {
    array += String("{\"name\":\"peqbank") + String(ii) + String("\",\"val\":");
    bool haveBypass = false;

    for(int nn = 0; nn < paramPeqBank[ii].numBands; nn++)
    {
      if(paramPeqBank[ii].bypass[nn])
        haveBypass = true;
    }

    if(haveBypass)
      array += String( "1}" );
    else
      array += String( "0}" );

    array += String( "," );
  }
  for( int ii = 0; ii < numPEQs; ii++ )
  {
    array += String("{\"name\":\"peq") + String(ii) + String("\",\"val\":");

    if( paramPeq[ii].bypass )
      array += String( "1}" );
    else
      array += String( "0}" );

    array += String( "," );
  }
  for( int ii = 0; ii < numHShelvs; ii++ )
  {
    array += String("{\"name\":\"hs") + String(ii) + String("\",\"val\":");

    if( paramHshelv[ii].bypass )
      array += String( "1}" );
    else
      array += String( "0}" );

    array += String( "," );
  }
  for( int ii = 0; ii < numLPs; ii++ )
  {
    array += String("{\"name\":\"lp") + String(ii) + String("\",\"val\":");

    if( paramLP[ii].bypass )
      array += String( "1}" );
    else
      array += String( "0}" );

   array += String( "," );
  }
  for( int ii = 0; ii < numPhases; ii++ )
  {
    array += String("{\"name\":\"ph") + String(ii) + String("\",\"val\":");

    if( paramPhase[ii].bypass )
      array += String( "1}" );
    else
      array += String( "0}" );

    array += String( "," );
  }
  for( int ii = 0; ii < numDelays; ii++ )
  {
    array += String("{\"name\":\"dly") + String(ii) + String("\",\"val\":");

    if( paramDelay[ii].bypass )
      array += String( "1}" );
    else
      array += String( "0}" );

   array += String( "," );
  }
  for( int ii = 0; ii < numGains; ii++ )
  {
    array += String("{\"name\":\"gn") + String(ii) + String("\",\"val\":");

    if( paramGain[ii].mute )
      array += String( "1}" );
    else
      array += String( "0}" );

    array += String( "," );
  }
  for( int ii = 0; ii < numCrossovers; ii++ )
  {
    array += String("{\"name\":\"xo") + String(ii) + String("\",\"val\":");

    if( paramCrossover[ii].lp_bypass || paramCrossover[ii].hp_bypass )
      array += String( "1}" );
    else
      array += String( "0}" );

    array += String( "," );
  }
  for( int ii = 0; ii < numFIRs; ii++ )
  {
    array += String("{\"name\":\"fir") + String(ii) + String("\",\"val\":");

    if( paramFir[ii].bypass )
      array += String( "1}" );
    else
      array += String( "0}" );

    array += String( "," );
  }

  if( array.length() > 1 )
   array = array.substring( 0, array.length()-1 );

  array += String( "]}" );

  return array;
}

//==============================================================================
/*! Handles the GET request for fc of all dsp blocks
 *
 */
String handleGetAllFcJson( void )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /allfc"));
  #endif

  if(!numHPs && !numLShelvs && !numPEQs && !numHShelvs && !numLPs && !numPhases && !numDelays && !numGains)
    return String("{\"fc\":[]}");

  // Build the JSON response manually. Via ArduinoJson it did not work somehow.
  String array( "{\"fc\":[" );
  for( int ii = 0; ii < numHPs; ii++ )
  {
    array += String("{\"name\":\"hp") + String(ii) + String("\",\"val\":");
    if( paramHP[ii].fc < 1000.0 )
      array += String( "\"HP<br><h4>" ) + String( static_cast<int>(paramHP[ii].fc) ) + String( " Hz</h4>\"}" );
    else
    {
      char buf[20];
      dtostrf( paramHP[ii].fc/1000.0 , 1, 1, buf );
      array += String( "\"HP<br><h4>" ) + String( buf ) + String( " kHz</h4>\"}" );
    }
    array += String( "," );
  }
  for( int ii = 0; ii < numLShelvs; ii++ )
  {
    array += String("{\"name\":\"ls") + String(ii) + String("\",\"val\":");
    char buf[20];
    dtostrf( paramLshelv[ii].gain , 1, 1, buf );
    array += String( "\"LShlv<br><h4>" ) + String( buf ) + String( " dB</h4>\"}" );
    array += String( "," );
  }
  for( int ii = 0; ii < numPEQs; ii++ )
  {
    array += String("{\"name\":\"peq") + String(ii) + String("\",\"val\":");
    if( paramPeq[ii].fc < 1000.0 )
      array += String( "\"PEQ<br><h4>" ) + String( static_cast<int>(paramPeq[ii].fc) ) + String( " Hz</h4>\"}" );
    else
    {
      char buf[20];
      dtostrf( paramPeq[ii].fc/1000.0 , 1, 1, buf );
      array += String( "\"PEQ<br><h4>" ) + String( buf ) + String( " kHz</h4>\"}" );
    }
    array += String( "," );
  }
  for( int ii = 0; ii < numHShelvs; ii++ )
  {
    array += String("{\"name\":\"hs") + String(ii) + String("\",\"val\":");
    char buf[20];
    dtostrf( paramHshelv[ii].gain , 1, 1, buf );
    array += String( "\"HShlv<br><h4>" ) + String( buf ) + String( " dB</h4>\"}" );
    array += String( "," );
  }
  for( int ii = 0; ii < numLPs; ii++ )
  {
    array += String("{\"name\":\"lp") + String(ii) + String("\",\"val\":");
    if( paramLP[ii].fc < 1000.0 )
      array += String( "\"LP<br><h4>" ) + String( static_cast<int>(paramLP[ii].fc) ) + String( " Hz</h4>\"}" );
    else
    {
      char buf[20];
      dtostrf( paramLP[ii].fc/1000.0 , 1, 1, buf );
      array += String( "\"LP<br><h4>" ) + String( buf ) + String( " kHz</h4>\"}" );
    }
    array += String( "," );
  }
  for( int ii = 0; ii < numPhases; ii++ )
  {
    array += String("{\"name\":\"ph") + String(ii) + String("\",\"val\":");
    if( paramPhase[ii].fc < 1000.0 )
      array += String( "\"Phase<br><h4>" ) + String( static_cast<int>(paramPhase[ii].fc) ) + String( " Hz</h4>\"}" );
    else
    {
      char buf[20];
      dtostrf( paramPhase[ii].fc/1000.0 , 1, 1, buf );
      array += String( "\"Phase<br><h4>" ) + String( buf ) + String( " kHz</h4>\"}" );
    }
    array += String( "," );
  }
  for( int ii = 0; ii < numDelays; ii++ )
  {
    array += String("{\"name\":\"dly") + String(ii) + String("\",\"val\":");
    char buf[20];
    dtostrf( paramDelay[ii].delay, 1, 1, buf );
    array += String( "\"Delay<br><h4>" ) + String( buf ) + String( " ms</h4>\"}" );
    array += String( "," );
  }
  for( int ii = 0; ii < numGains; ii++ )
  {
    array += String("{\"name\":\"gn") + String(ii) + String("\",\"val\":");
    char buf[20];
    dtostrf( paramGain[ii].gain , 1, 1, buf );
    array += String( "\"Gain<br><h4>" ) + String( buf ) + String( " dB</h4>\"}" );
    array += String( "," );
  }

  if( array.length() > 1 )
   array = array.substring( 0, array.length()-1 );

  array += String( "]}" );

  return array;
}

//==============================================================================
/*! Handles the GET request for all input selections
 *
 */
void handleGetAllInputsJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /allinputs"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();
  JsonVariant& jsonResponse = response->getRoot();

  String str;
  uint8_t val;
  String key[] = {"in0", "in1", "in2", "in3", "in4", "in5", "in6", "in7"};

  if(currentPlugInName == String(F("stereoforever")) || currentPlugInName == String(F("The Room")))
    jsonResponse["num"] = 0;
  else
    jsonResponse["num"] = numInputs;

  for( int nn = 0; nn < numInputs; nn++ )
  {
    str = String("0x");
    for( int ii = 0; ii < 4; ii++ )
    {
      val = (paramInputs[nn].sel>>(24-ii*8)) & 0xFF;
      if( val < 0x10 )
        str = str + String( "0") + String( val, HEX );
      else
        str = str + String( val, HEX );
    }
    jsonResponse[key[nn]] = str;
  }

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for SPDIF output multiplexer
 *
 */
void handleGetSpdifOutJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /spdifout"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();
  JsonVariant& jsonResponse = response->getRoot();

  jsonResponse["spdifleft"] = uinttohexstring( spdifOutput.selectionLeft );
  jsonResponse["spdifright"] = uinttohexstring( spdifOutput.selectionRight );

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the GET request for access point configuration
 *
 */
void handleGetWifiConfigJson( AsyncWebServerRequest* request )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /wificonfig"));
  #endif

  AsyncJsonResponse* response = new AsyncJsonResponse();
  JsonVariant& jsonResponse = response->getRoot();
  jsonResponse["apname"] = Settings.apname;
  jsonResponse["apchannel"] = Settings.apchannel;
  jsonResponse["ssid"] = Settings.ssid;  // the stored password is never sent
  // Joined the stored network; ip is where the DSP is reachable there
  const bool connected = WiFi.status() == WL_CONNECTED;
  jsonResponse["connected"] = connected;
  if( connected )
  {
    jsonResponse["ip"] = WiFi.localIP().toString();
    char signal[WIFI_SIGNAL_SIZE];
    wifiSignalText( signal, sizeof( signal ), WiFi.RSSI() );
    jsonResponse["signal"] = signal;  // non-const: ArduinoJson copies it
  }
  // AP runs open because the stored password is invalid (until restart with a valid one)
  jsonResponse["apopenfallback"] = (bool)apOpenFallback;
  // "AP off while connected" and whether the AP is running now
  jsonResponse["apoff"] = (bool)Settings.apOffWhileConnected;
  jsonResponse["apup"] = (bool)apUp;
  if( apOpenFallback && apPasswordError )
    jsonResponse["appwderror"] = apPasswordError;

  response->setLength();
  request->send(response);
}

//==============================================================================
/*! Handles the POST request for Input selection
 *
 */
void handlePostInputJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /input"));
  #endif


  softMuteDAC();


  int idx = root["idx"].as<String>().toInt();
  paramInputs[idx].sel = (uint32_t)strtoul( root["sel"].as<String>().c_str(), NULL, 16 );

  setInput( idx );


  softUnmuteDAC();
}

//==============================================================================
/*! Handles the POST request for High Pass parameter
 *
 */
void handlePostHpJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /hp"));
  #endif


  uint32_t idx = static_cast<uint32_t>(root["idx"].as<String>().toInt());
  paramHP[idx].fc = root["fc"].as<String>().toFloat();
  paramHP[idx].typ = static_cast<tFilterType>(root["typ"].as<String>().toInt());
  if( root["bypass"].as<String>().toInt() == 0 )
    paramHP[idx].bypass = false;
  else
    paramHP[idx].bypass = true;

  setHighPass( idx );

}

//==============================================================================
/*! Handles the POST request for Low Shelving parameter
 *
 */
void handlePostLshelvJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /lshelv"));
  #endif


  uint32_t idx = static_cast<uint32_t>(root["idx"].as<String>().toInt());
  paramLshelv[idx].gain = root["gain"].as<String>().toFloat();
  paramLshelv[idx].fc = root["fc"].as<String>().toFloat();
  paramLshelv[idx].slope = root["slope"].as<String>().toFloat();
  if( root["bypass"].as<String>().toInt() == 0 )
    paramLshelv[idx].bypass = false;
  else
    paramLshelv[idx].bypass = true;

  setLowShelving( idx );
}

//==============================================================================
/*! Handles the POST request for PEQ parameter
 *
 */
void handlePostPeqJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /peq"));
  #endif


  uint32_t idx = static_cast<uint32_t>(root["idx"].as<String>().toInt());
  paramPeq[idx].gain = root["gain"].as<String>().toFloat();
  paramPeq[idx].fc = root["fc"].as<String>().toFloat();
  paramPeq[idx].Q = root["Q"].as<String>().toFloat();
  if( root["bypass"].as<String>().toInt() == 0 )
    paramPeq[idx].bypass = false;
  else
    paramPeq[idx].bypass = true;

  setPEQ( idx );
}

//==============================================================================
/*! Handles the POST request for Peqbank parameter
 *
 */
void handlePostPeqbankJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /peqbank"));
  #endif


  uint32_t idx = static_cast<uint32_t>(root["idx"].as<String>().toInt());
  paramPeqBank[idx].numBands = static_cast<uint32_t>(root["numbands"].as<String>().toInt());
  for(int nn = 0; nn < paramPeqBank[idx].numBands; nn++)
  {
    paramPeqBank[idx].gain[nn] = root["V0"][nn].as<String>().toFloat();
    paramPeqBank[idx].fc[nn] = root["fc"][nn].as<String>().toFloat();
    paramPeqBank[idx].Q[nn] = root["Q"][nn].as<String>().toFloat();
    if(root["bypass"][nn].as<String>().toInt() == 0)
      paramPeqBank[idx].bypass[nn] = false;
    else
      paramPeqBank[idx].bypass[nn] = true;
  }
  setPeqBank(idx);
}

//==============================================================================
/*! Handles the POST request for High Shelving parameter
 *
 */
void handlePostHshelvJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /hshelv"));
  #endif


  uint32_t idx = static_cast<uint32_t>(root["idx"].as<String>().toInt());
  paramHshelv[idx].gain = root["gain"].as<String>().toFloat();
  paramHshelv[idx].fc = root["fc"].as<String>().toFloat();
  paramHshelv[idx].slope = root["slope"].as<String>().toFloat();
  if( root["bypass"].as<String>().toInt() == 0 )
    paramHshelv[idx].bypass = false;
  else
    paramHshelv[idx].bypass = true;

  setHighShelving( idx );
}

//==============================================================================
/*! Handles the POST request for Low Pass parameter
 *
 */
void handlePostLpJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /lp"));
  #endif


  uint32_t idx = static_cast<uint32_t>(root["idx"].as<String>().toInt());
  paramLP[idx].fc = root["fc"].as<String>().toFloat();
  paramLP[idx].typ = static_cast<tFilterType>(root["typ"].as<String>().toInt());
  if( root["bypass"].as<String>().toInt() == 0 )
    paramLP[idx].bypass = false;
  else
    paramLP[idx].bypass = true;

  setLowPass( idx );
}


//==============================================================================
/*! Handles the POST request for Phase parameter
 *
 */
void handlePostPhaseJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /phase"));
  #endif


  uint32_t idx = static_cast<uint32_t>(root["idx"].as<String>().toInt());
  paramPhase[idx].fc = root["fc"].as<String>().toFloat();
  paramPhase[idx].Q = root["Q"].as<String>().toFloat();
  if( root["inv"].as<String>() == "true" )
    paramPhase[idx].inv = true;
  else
    paramPhase[idx].inv = false;

  if( root["bypass"].as<String>().toInt() == 0 )
    paramPhase[idx].bypass = false;
  else
    paramPhase[idx].bypass = true;

  setPhase( idx );
}

//==============================================================================
/*! Handles the POST request for Delay parameter
 *
 */
void handlePostDelayJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /delay"));
  #endif

  Serial.println( root["idx"].as<String>() );
  Serial.println( root["delay"].as<String>() );

  uint32_t idx = static_cast<uint32_t>(root["idx"].as<String>().toInt());
  paramDelay[idx].delay = root["delay"].as<String>().toFloat();
  if( root["bypass"].as<String>().toInt() == 0 )
    paramDelay[idx].bypass = false;
  else
    paramDelay[idx].bypass = true;

  setDelay( idx );
}

//==============================================================================
/*! Handles the POST request for Gain parameter
 *
 */
void handlePostGainJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /gain"));
  #endif


  uint32_t idx = static_cast<uint32_t>(root["idx"].as<String>().toInt());
  paramGain[idx].gain = root["gain"].as<String>().toFloat();
  if( root["mute"].as<String>().toInt() == 0 )
    paramGain[idx].mute = false;
  else
    paramGain[idx].mute = true;

  setGain( idx );
}

//==============================================================================
/*! Handles the POST request for Low Pass parameter
 *
 */
void handlePostXoJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /xo"));
  #endif

  Serial.println( root["idx"].as<String>() );
  Serial.println( root["lp_fc"].as<String>() );
  Serial.println( root["lp_typ"].as<String>() );
  Serial.println( root["hp_fc"].as<String>() );
  Serial.println( root["hp_typ"].as<String>() );

  uint32_t idx = static_cast<uint32_t>(root["idx"].as<String>().toInt());
  paramCrossover[idx].lp_fc = root["lp_fc"].as<String>().toFloat();
  paramCrossover[idx].lp_typ = static_cast<tFilterType>(root["lp_typ"].as<String>().toInt());
  if( root["lp_bypass"].as<String>().toInt() == 0 )
    paramCrossover[idx].lp_bypass = false;
  else
    paramCrossover[idx].lp_bypass = true;

  paramCrossover[idx].hp_fc = root["hp_fc"].as<String>().toFloat();
  paramCrossover[idx].hp_typ = static_cast<tFilterType>(root["hp_typ"].as<String>().toInt());
  if( root["hp_bypass"].as<String>().toInt() == 0 )
    paramCrossover[idx].hp_bypass = false;
  else
    paramCrossover[idx].hp_bypass = true;

  setCrossover( idx );
}

//==============================================================================
/*! Handles the POST request for a FIR impulse response
 *
 */
void handlePostFirBypassJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /firbypass"));
  #endif

  Serial.println( root["idx"].as<String>() );

  uint32_t idx = static_cast<uint32_t>(root["idx"].as<String>().toInt());
  if( root["bypass"].as<String>().toInt() == 0 )
    paramFir[idx].bypass = false;
  else
    paramFir[idx].bypass = true;

  if(paramFir[idx].bypass)
    Serial.println("Bypass");

  setFir( idx );
}

//==============================================================================
/*! Handles the POST request for Master Volume
 *
 */
void handlePostMasterVolumeJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /mvol"));
  #endif



  // checked by validatePostMasterVolumeJson(): a refused value leaves the volume as it is
  parseVolume( root["vol"].as<String>().c_str(), masterVolume.val, masterVolumeMaxDb( isMatrixPlugin() ) );

  setMasterVolume();
  matrixMasterVolumeChanged();
  updateUI();
}

//==============================================================================
/*! Handles the POST request for Preset Selection
 *
 */
void handlePostPresetJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /preset"));
  #endif

  #if HAVE_DISPLAY
  if( haveDisplay )
    myDisplay.drawSwitchingPreset();
  #endif


  Serial.println( root["pre"].as<String>() );

  // checked by validatePostPresetJson(); dip: a Preset test label, see applyPresetSwitch()
  applyPresetSwitch( root["pre"].as<uint8_t>(), true, root["dip"] | false );

  matrixEndPresetSwitch();
}

//==============================================================================
/*! Handles the POST request for device configuration
 *
 */
void handlePostConfigJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /config"));
  #endif



  Settings.addonid = root["aid"].as<String>().toInt();
  if( root["vpot"].as<String>() == "true" )
    Settings.vpot = true;
  else
    Settings.vpot = false;
  Settings.adcsum = root["adcsum"].as<String>().toInt();

  writeSettings();

  enableVolPot();
  changeChannelSummationADC();
}

//==============================================================================
/*! Handles the POST request for storing current preset
 *
 */
void handlePostStore( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /store"));
  #endif

  String fileName = presetUsrparamFile[currentPreset];

  if( SPIFFS.exists( fileName ) )
  {
    if( SPIFFS.remove( fileName ) )
      Serial.println( fileName + " deleted" );
    else
      Serial.println( "[ERROR] Deleting " + fileName );
  }

  Serial.println( "Writing " + fileName );
  File fileUserParams = SPIFFS.open( fileName, "w" );
  if( !fileUserParams )
    Serial.println( "[ERROR] Failed to open " + fileName );
  else
    Serial.println( "Opened " + fileName );

  uint32_t totalSize = 0;
  for( int ii = 0; ii < numInputs; ii++ )
  {
    size_t len = fileUserParams.write( (uint8_t*)&(paramInputs[ii]), sizeof(tInput) );
    if( len != sizeof(tInput) )
      Serial.println( "[ERROR] Writing inputs to " + presetUsrparamFile[currentPreset] );
    totalSize += len;
  }

  for( int ii = 0; ii < numFIRs; ii++ )
  {
    size_t len = fileUserParams.write((uint8_t*)&(paramFir[ii].addr), sizeof(uint16_t));
    len += fileUserParams.write((uint8_t*)&(paramFir[ii].numCoeffs), sizeof(uint16_t));
    len += fileUserParams.write((uint8_t*)&(paramFir[ii].bypass), sizeof(bool));
    if(len != (2 * sizeof(uint16_t) + sizeof(bool)))
      Serial.println( "[ERROR] Writing FIRs to " + presetUsrparamFile[currentPreset] );
    else
    {
      len = fileUserParams.write((uint8_t*)(paramFir[ii].ir), sizeof(float) * paramFir[ii].numCoeffs);
      if(len != sizeof(float) * paramFir[ii].numCoeffs)
        Serial.println( "[ERROR] Reading FIR IR from " + presetUsrparamFile[currentPreset] );
    }
    totalSize += len;
  }

  for( int ii = 0; ii < numHPs; ii++ )
  {
    size_t len = fileUserParams.write( (uint8_t*)&(paramHP[ii]), sizeof(tHPLP) );
    if( len != sizeof(tHPLP) )
      Serial.println( "[ERROR] Writing HPs to " + presetUsrparamFile[currentPreset] );
    totalSize += len;
  }

  for( int ii = 0; ii < numLShelvs; ii++ )
  {
    size_t len = fileUserParams.write( (uint8_t*)&(paramLshelv[ii]), sizeof(tShelving) );
    if( len != sizeof(tShelving) )
      Serial.println( "[ERROR] Writing LShelvs to " + presetUsrparamFile[currentPreset] );
    totalSize += len;
  }

  for( int ii = 0; ii < numPEQs; ii++ )
  {
    size_t len = fileUserParams.write( (uint8_t*)&(paramPeq[ii]), sizeof(tPeq) );
    if( len != sizeof(tPeq) )
      Serial.println( "[ERROR] Writing PEQs to " + presetUsrparamFile[currentPreset] );
    totalSize += len;
  }

  for( int ii = 0; ii < numHShelvs; ii++ )
  {
    size_t len = fileUserParams.write( (uint8_t*)&(paramHshelv[ii]), sizeof(tShelving) );
    if( len != sizeof(tShelving) )
      Serial.println( "[ERROR] Writing HShelvs to " + presetUsrparamFile[currentPreset] );
    totalSize += len;
  }

  for( int ii = 0; ii < numCrossovers; ii++ )
  {
    size_t len = fileUserParams.write( (uint8_t*)&(paramCrossover[ii]), sizeof(tCrossover) );
    if( len != sizeof(tCrossover) )
      Serial.println( "[ERROR] Writing XOs to " + presetUsrparamFile[currentPreset] );
    totalSize += len;
  }

  for( int ii = 0; ii < numLPs; ii++ )
  {
    size_t len = fileUserParams.write( (uint8_t*)&(paramLP[ii]), sizeof(tHPLP) );
    if( len != sizeof(tHPLP) )
      Serial.println( "[ERROR] Writing LPs to " + presetUsrparamFile[currentPreset] );
    totalSize += len;
  }

  for( int ii = 0; ii < numPhases; ii++ )
  {
    size_t len = fileUserParams.write( (uint8_t*)&(paramPhase[ii]), sizeof(tPhase) );
    if( len != sizeof(tPhase) )
      Serial.println( "[ERROR] Writing Phases to " + presetUsrparamFile[currentPreset] );
    totalSize += len;
  }

  for( int ii = 0; ii < numDelays; ii++ )
  {
    size_t len = fileUserParams.write( (uint8_t*)&(paramDelay[ii]), sizeof(tDelay) );
    if( len != sizeof(tDelay) )
      Serial.println( "[ERROR] Writing Delays to " + presetUsrparamFile[currentPreset] );
    totalSize += len;
  }

  for( int ii = 0; ii < numGains; ii++ )
  {
    size_t len = fileUserParams.write( (uint8_t*)&(paramGain[ii]), sizeof(tGain) );
    if( len != sizeof(tGain) )
      Serial.println( "[ERROR] Writing Gains to " + presetUsrparamFile[currentPreset] );
    totalSize += len;
  }

  size_t len = fileUserParams.write( (uint8_t*)&masterVolume, sizeof(tMasterVolume) );
  if( len != sizeof(tMasterVolume) )
    Serial.println( "[ERROR] Writing masterVolume to " + presetUsrparamFile[currentPreset] );
  totalSize += len;

  len = fileUserParams.write( (uint8_t*)&spdifOutput, sizeof(tSpdifOutput) );
  if( len != sizeof(tSpdifOutput) )
    Serial.println( "[ERROR] Writing SPDIF out to " + presetUsrparamFile[currentPreset] );
  totalSize += len;

  for(int ii = 0; ii < numPeqBanks; ii++)
  {
    size_t len = fileUserParams.write((uint8_t*)&(paramPeqBank[ii].numBands), sizeof(uint16_t));
    len += fileUserParams.write((uint8_t*)(paramPeqBank[ii].gain), sizeof(float) * MAX_BANDS_PER_PEQBANK);
    len += fileUserParams.write((uint8_t*)(paramPeqBank[ii].fc), sizeof(float) * MAX_BANDS_PER_PEQBANK);
    len += fileUserParams.write((uint8_t*)(paramPeqBank[ii].Q), sizeof(float) * MAX_BANDS_PER_PEQBANK);
    len += fileUserParams.write((uint8_t*)(paramPeqBank[ii].bypass), sizeof(bool) * MAX_BANDS_PER_PEQBANK);
    if(len != sizeof(uint16_t) + 3 * sizeof(float) * MAX_BANDS_PER_PEQBANK + sizeof(bool) * MAX_BANDS_PER_PEQBANK)
    {  
      Serial.print(F("[ERROR] Writing Peqbank to "));
      Serial.println(presetUsrparamFile[currentPreset]);
    }
    totalSize += len;
  }

  fileUserParams.flush();
  fileUserParams.close();

  Serial.print(F("Wrote "));
  Serial.print( totalSize );
  Serial.println(F("bytes"));

  fileName = presetAddonCfgFile[currentPreset];

  if( SPIFFS.exists( fileName ) )
  {
    if( SPIFFS.remove( fileName ) )
      Serial.println( fileName + " deleted" );
    else
      Serial.println( "[ERROR] Deleting " + fileName );
  }

  Serial.println( "Writing " + fileName );
  File fileAddonConfig = SPIFFS.open( fileName, "w" );
  if( !fileAddonConfig )
    Serial.println( "[ERROR] Failed to open " + fileName );
  else
    Serial.println( "Opened " + fileName );

  totalSize = 0;

  if( Settings.addonid == ADDON_B )
  {
    size_t len = fileAddonConfig.write( currentAddOnCfg, 3 );
    if( len != 3 )
      Serial.println( "[ERROR] Writing AddOn config to " + fileName );
    totalSize += len;
  }

  fileAddonConfig.flush();
  fileAddonConfig.close();

  Serial.print(F("Wrote "));
  Serial.print( totalSize );
  Serial.println(F("bytes"));
}

//==============================================================================
/*! Handles the POST request for storing addon configuration
 *
 */
/*! Byte n of the Add-on config in a POST /addoncfg body (hex text). */
static uint8_t addOnByte( JsonObject root, int n )
{
  return (uint8_t)strtoul( root["i2c"][n].as<String>().c_str(), NULL, 16 );
}

/*! Non-matrix Plugins (the matrix Plugin answers POST /addoncfg in setupWebserver()). */
void handlePostAddonConfigJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /addoncfg"));
  #endif

  softMuteDAC();

  if( Settings.addonid == ADDON_B )
  {
      int len = root["len"].as<String>().toInt();
    for( int ii = 0; ii < len; ii++ )
      Serial.println( root["i2c"][ii].as<String>() );

    writeAddOnBConfig( addOnByte( root, 0 ), addOnByte( root, 1 ), addOnByte( root, 2 ) );
  }


  softUnmuteDAC();
}

//==============================================================================
/*! Handles the POST request for device configuration
 *
 */
void handlePostWifiConfigJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /wifi"));
  #endif



  Settings.ssid = root["ssid"].as<String>();
  // An empty SSID forgets the network, password included
  Settings.password = Settings.ssid.length() > 0 ? root["pwd"].as<String>() : String();

  writeSettings();
}

//==============================================================================
/*! Checks the WiFi (STA) credentials before they are queued. Returns a message
 *  for the UI or NULL.
 */
/*! POST /mvol: a number in MASTER_VOLUME_MIN_DB..masterVolumeMaxDb() (as text or number). */
static const char* validatePostMasterVolumeJson( JsonObject root )
{
  float db;
  const bool matrix = isMatrixPlugin();
  if( parseVolume( root["vol"].as<String>().c_str(), db, masterVolumeMaxDb( matrix ) ) )
    return NULL;
  return matrix ? "vol must be a number from -120 to 20 dB" : "vol must be a number from -120 to 0 dB";
}

/*! POST /preset: "pre" is a Preset index 0..MAX_NUM_PRESETS-1; optional "dip" (bool) marks a
 *  Preset test label switch. */
static const char* validatePostPresetJson( JsonObject root )
{
  JsonVariant pre = root["pre"];
  if( !( pre.is<int>() && pre.as<int>() >= 0 && pre.as<int>() < MAX_NUM_PRESETS ) )
    return "pre must be a Preset index 0-3";
  return root.containsKey( "dip" ) && !root["dip"].is<bool>() ? "dip must be true or false" : NULL;
}

static const char* validatePostWifiConfigJson( JsonObject root )
{
  return staConfigError( root["ssid"].as<String>().c_str(), root["pwd"].as<String>().c_str() );
}

//==============================================================================
/*! Handles the POST request for "AP off while connected". Applied at runtime
 *  by the WiFi task.
 */
void handlePostApOffJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /apoff"));
  #endif

  Settings.apOffWhileConnected = root["apoff"].as<bool>();
  writeSettings();
}

//==============================================================================
/*! Checks the POST /apoff body. Returns a message for the UI or NULL.
 */
static const char* validatePostApOffJson( JsonObject root )
{
  return root["apoff"].is<bool>() ? NULL : "apoff must be true or false";
}

//==============================================================================
/*! Handles the POST request for access point password
 *
 */
void handlePostPasswordApJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /pwdap"));
  #endif



  Settings.pwdap = root["pwdap"].as<String>();
  Settings.apname = root["apname"].as<String>();
  Settings.apchannel = root["apchannel"].as<int>();

  writeSettings();
}

//==============================================================================
/*! Checks the access point settings before they are queued. Returns a message
 *  for the UI or NULL.
 */
static const char* validatePostPasswordApJson( JsonObject root )
{
  return apConfigError( root["pwdap"].as<String>().c_str(), root["apname"].as<String>().c_str(),
                        root["apchannel"].as<int>() );
}

//==============================================================================
/*! Handles the POST request for SPDIF output multiplexer
 *
 */
void handlePostSpdifOutJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /spdifout"));
  #endif



  spdifOutput.selectionLeft = (uint32_t)strtoul( root["spdifleft"].as<String>().c_str(), NULL, 16 );
  spdifOutput.selectionRight = (uint32_t)strtoul( root["spdifright"].as<String>().c_str(), NULL, 16 );

  setSpdifOutputRouting();
}

//==============================================================================
/*! Handles a file upload
 *
 */
void handleFileUpload( AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
{
  if (!index)
  {
    #if DEBUG_PRINT
    Serial.println(F("POST /upload"));
    #endif

    // format filesystem first if required by request
    if(request->hasParam("format"))
    {
      AsyncWebParameter* format = request->getParam(1);
      if(format->value().toInt() == 1)
      {
        bool formatted = SPIFFS.format();
        if(formatted)
          Serial.println(F("Success formatting"));
        else
          Serial.println(F("[ERROR] Failed while formatting"));
      }
    }

    if( request->hasParam( "fname" ) )
    {
      AsyncWebParameter* fname = request->getParam(0);
      String fileName = String( "/" ) + fname->value();
      Serial.println( fileName );
      if( SPIFFS.exists( fileName ) )
      {
        if( SPIFFS.remove( fileName ) )
          Serial.println( fileName + " deleted." );
        else
          Serial.println( "[ERROR] Deleting " + fileName );
      }

      // Delete old presets and addon configuration if uploading new plugin
      if( fileName == String( "/dsp.fw") )
      {
        for( int ii = 0; ii < MAX_NUM_PRESETS; ii++ )
        {
          if( SPIFFS.exists( presetUsrparamFile[ii] ) )
          {
            if( SPIFFS.remove( presetUsrparamFile[ii] ) )
              Serial.println( presetUsrparamFile[ii] + " deleted." );
            else
              Serial.println( "[ERROR] Deleting " + presetUsrparamFile[ii] );
          }

          if( SPIFFS.exists( presetAddonCfgFile[ii] ) )
          {
            if( SPIFFS.remove( presetAddonCfgFile[ii] ) )
              Serial.println( presetAddonCfgFile[ii] + " deleted." );
            else
              Serial.println( "[ERROR] Deleting " + presetAddonCfgFile[ii] );
          }
        }
      }

      fileUpload = SPIFFS.open( fileName, "w" );
      if( !fileUpload )
        Serial.println( "[ERROR] Failed to open " + fileName );
      else
        Serial.println( "Opened " + fileName );
    }
  }

  size_t written = 0;
  if( len > 0 )
    written = fileUpload.write( data, len );

  if( written != len )
    Serial.println( "[ERROR] Writing file" );

  Serial.print( "." );

  if( index + len >= total )
  {
    fileUpload.flush();
    fileUpload.close();

    AsyncWebParameter* fname = request->getParam(0);
    String fileName = String( "/" ) + fname->value();
    fileUpload = SPIFFS.open( fileName );
    written = fileUpload.size();
    fileUpload.close();

    Serial.println( "[OK]" );
    Serial.println( "Upload complete." + String(written) + "bytes written." );
  }
}

//==============================================================================
/*! Handles upload of an ir file
 *
 */
void handleIrUpload( AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
{
  if(!index)
  {
    #if DEBUG_PRINT
    Serial.println(F("POST /fir"));
    #endif
    if( request->hasParam( "idx" ) )
    {
      AsyncWebParameter* idx = request->getParam(0);
      currentFirUploadIdx = idx->value().toInt();
    }
    if(request->hasParam("bypass"))
    {
      AsyncWebParameter* bypass = request->getParam(1);
      if( bypass->value().toInt() )
        paramFir[currentFirUploadIdx].bypass = true;
      else
        paramFir[currentFirUploadIdx].bypass = false;
    }
  }

  if( len > 0 )
  {
    for( int kk = 0; kk < len; kk++ )
    {
      if(index + kk < sizeof(float) * paramFir[currentFirUploadIdx].numCoeffs)
        ((uint8_t*)(paramFir[currentFirUploadIdx].ir))[index + kk] = data[kk];
    }
  }

  if( index + len >= total )
  {
    // Upload to the DSP runs on the I2C worker; the request is answered at once.
    const uint8_t firIdx = currentFirUploadIdx;
    if( !i2cPost( [firIdx]()
    {
      softMuteDAC();
      setFir( firIdx );
      delay(250);
      softUnmuteDAC();
      Serial.println(F("[OK]"));
    }))
      Serial.println(F("[ERROR] I2C queue full, FIR not uploaded"));
  }

}


//==============================================================================
/*! Handles the POST request for names
 *
 */
void handlePostNamesJson( JsonObject root )
{
  #if DEBUG_PRINT
  Serial.println(F("POST /chname"));
  #endif



  for(int ii = 0; ii < root["inputs"].size(); ii++)
  {
    if(ii < NUMCHANNELNAMES)
      channelNames[ii] = root["inputs"][ii].as<String>().substring(0,16);
  }
  for(int ii = 0; ii < root["outputs"].size(); ii++)
  {
    if(root["inputs"].size() + ii < NUMCHANNELNAMES)
      channelNames[root["inputs"].size() + ii] = root["outputs"][ii].as<String>().substring(0,16);
  }
  for(int ii = 0; ii < root["presets"].size(); ii++)
  {
    if(ii < NUMPRESETS)
      presetNames[ii] = root["presets"][ii].as<String>().substring(0,16);
  }
  writeChannelNames();
  
  needUpdateUI = true;
}

//==============================================================================
/*! Handles the GET request for all names
 *
 */
String handleGetAllNamesJson( void )
{
  #if DEBUG_PRINT
  Serial.println(F("GET /allnames"));
  #endif

  // Build the JSON response manually. Via ArduinoJson it did not work somehow.
  String array("{");
  array += String("\"inputs\":[");
  if(numInputs > 0)
  {
    for(int ii = 0; ii < numInputs-1; ii++)
      array += String("\"") + channelNames[ii] + String("\",");
    array += String("\"") + channelNames[numInputs-1];
  }
  array += String("\"],");

  array += String("\"outputs\":[");
  if(numOutputs > 0)
  {
    for(int ii = 0; ii < numOutputs-1; ii++)
      array += String("\"") + channelNames[numInputs + ii] + String("\",");
    array += String("\"") + channelNames[numInputs + numOutputs - 1];
  }
  array += String("\"],");

  array += String("\"presets\":[");
  for(int ii = 0; ii < NUMPRESETS-1; ii++)
    array += String("\"") + presetNames[ii] + String("\",");
  array += String("\"") + presetNames[NUMPRESETS - 1];
  array += String("\"],");

  array += String("\"sources\":[");
  if(currentPlugInName == String(F("stereoforever")) || currentPlugInName == String(F("The Room")))
  {
    for(int ii = 0; ii < kNumSourceNames-1; ii++)
      array += String("\"") + sourceNames[ii] + String("\",");
    array += String("\"") + sourceNames[kNumSourceNames - 1];
    array += String("\"");
  }
  array += String("],");
  array += String("\"selvinput\":") + String(currentVirtualInput);

  array += String("}");
  return array;
}

static const char* const OUT_OF_MEMORY = "not enough memory";

/*! Answers 503 for a request body or a text there was no memory for. */
static void sendOutOfMemory( AsyncWebServerRequest* request )
{
  request->send( 503, "text/plain", OUT_OF_MEMORY );
}

//==============================================================================
/*! Reassembles the chunked POST body and parses it. Returns the document once
 *  the body is complete and valid; otherwise NULL (more chunks to come, or the
 *  request has been answered with an error).
 */
static std::shared_ptr<DynamicJsonDocument> readJsonBody( AsyncWebServerRequest* request, uint8_t* data, size_t len,
                                                          size_t index, size_t total, size_t jsonCapacity )
{
  char* body = (char*)request->_tempObject;  // freed by the request
  const bool hadBody = ( body != NULL );
  BodyResult res = bodyChunk( body, data, len, index, total, BODY_MAX_SIZE );
  request->_tempObject = body;

  if( res == BODY_NO_MEMORY )
  {
    sendOutOfMemory( request );
    return NULL;
  }
  if( res == BODY_REJECTED )
  {
    if( index == 0 || hadBody )  // answer once
      request->send( 413, "text/plain", "Bad or too large body" );
    return NULL;
  }
  if( res != BODY_COMPLETE )
    return NULL;

  std::shared_ptr<DynamicJsonDocument> doc = std::make_shared<DynamicJsonDocument>( jsonCapacity );
  DeserializationError err = deserializeJson( *doc, (const char*)body );
  if( err )
  {
    Serial.print( F("[ERROR] postJson(): Deserialization failed. ") );
    Serial.println( err.c_str() );
    request->send( 400, "text/plain", err.c_str() );
    return NULL;
  }
  return doc;
}

//==============================================================================
/*! A 200 response that streams `text` from its one heap copy, in chunks of at most the TCP send
 *  buffer. request->send( 200, type, text.c_str() ) holds three more copies while it sends (the
 *  String argument, the response's own, a substring of it), and with full Channels the matrix
 *  state is some 25 KB: the heap could not place the last copy, and core 1.0.6's String::move
 *  then read from NULL (a reboot on the ninth full Channel). */
static AsyncWebServerResponse* beginTextResponse( AsyncWebServerRequest* request, const char* type, std::string&& text )
{
  std::shared_ptr<std::string> body = std::make_shared<std::string>( std::move( text ) );
  return request->beginResponse( type, body->size(), [body]( uint8_t* buf, size_t maxLen, size_t index ) -> size_t
  {
    if( index >= body->size() )
      return 0;
    const size_t n = std::min( maxLen, body->size() - index );
    memcpy( buf, body->data() + index, n );
    return n;
  });
}

/*! Answers 200 with `text`, see beginTextResponse(); 503 if it is empty (out of memory). */
static void sendText( AsyncWebServerRequest* request, const char* type, std::string&& text )
{
  if( text.empty() )
    sendOutOfMemory( request );
  else
    request->send( beginTextResponse( request, type, std::move( text ) ) );
}

//==============================================================================
/*! Reads the POST body and queues `apply` for the I2C worker. The request is
 *  answered right away; nothing here touches I2C.
 */
static void postJson( AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total,
                      void (*apply)( JsonObject ), size_t jsonCapacity = 1024,
                      const char* (*validate)( JsonObject ) = NULL )
{
  std::shared_ptr<DynamicJsonDocument> doc = readJsonBody( request, data, len, index, total, jsonCapacity );
  if( !doc )
    return;

  if( validate )
  {
    const char* msg = validate( doc->as<JsonObject>() );
    if( msg )
    {
      request->send( 400, "text/plain", msg );
      return;
    }
  }

  if( !i2cPost( [doc, apply]() { apply( doc->as<JsonObject>() ); } ) )
    request->send( 503, "text/plain", "Busy" );
  else
    request->send( 200, "text/plain", "" );
}

/*! True if the web server parsed the request body as form data (it then never calls the body handler). */
static bool hasFormParam( AsyncWebServerRequest* request )
{
  for( size_t i = 0; i < request->params(); i++ )
    if( request->getParam( i )->isPost() )
      return true;
  return false;
}

/*! Answers POST /matrix/filterfile: 200 with the new matrix state, else {"errors":[...]} with
 *  400 (bad file or request), 409 (Preset conflict) or 503 (busy). */
static void filterFileImport( AsyncWebServerRequest* request, const char* text, size_t len )
{
  std::vector<std::string> errors;
  if( !request->hasParam( "ch" ) || !request->hasParam( "idx" ) || !request->hasParam( "preset" ) )
  {
    errors.push_back( "missing ch, idx or preset" );
    request->send( 400, "application/json", filterFileErrorsJson( errors ).c_str() );
    return;
  }
  std::string state;
  const MatrixEditResult edit = matrixImportFilterFile( request->getParam( "ch" )->value().c_str(),
                                                        request->getParam( "idx" )->value().toInt(),
                                                        request->getParam( "preset" )->value().toInt(),
                                                        text, len, errors, state );
  if( edit.ok() )
    sendText( request, "application/json", std::move( state ) );
  else
    request->send( matrixEditHttpStatus( edit.status ), "application/json", filterFileErrorsJson( errors ).c_str() );
  logHeap( "POST /matrix/filterfile" );
}

void setupWebserver (void)
{
  if( isMatrixPlugin() )
  {
    // The matrix page is part of the firmware; the model runs here, only the DSP writes are queued.
    server.on( "/",       HTTP_GET, [](AsyncWebServerRequest *request ) { request->send_P( 200, "text/html", matrixpage_html ); });
    // Every "/matrix/..." route comes before the "/matrix" GET and POST handlers: ESPAsyncWebServer
    // gives a request to the first matching handler, and "/matrix" also matches "/matrix/<x>"
    // (test/test_webroutes.py checks the order).
    // Filter file export of one Channel: ?ch=bus|out&idx=n.
    server.on( "/matrix/filterfile", HTTP_GET, [](AsyncWebServerRequest *request )
    {
      std::string text;
      if( request->hasParam( "ch" ) && request->hasParam( "idx" ) )
        text = matrixFilterFile( request->getParam( "ch" )->value().c_str(), request->getParam( "idx" )->value().toInt() );
      if( text.empty() )
      {
        request->send( 400, "text/plain", "no such channel" );
        return;
      }
      AsyncWebServerResponse* response = beginTextResponse( request, "text/plain; charset=utf-8", std::move( text ) );
      response->addHeader( "Content-Disposition", "attachment; filename=\"filter-" + request->getParam( "ch" )->value()
                           + String( request->getParam( "idx" )->value().toInt() + 1 ) + ".txt\"" );
      request->send( response );
    });
    server.on( "/matrix/coeffs", HTTP_GET, [](AsyncWebServerRequest *request )
    {
      std::string reply;
      if( request->hasParam( "ch" ) && request->hasParam( "idx" ) )
        reply = matrixCoeffs( request->getParam( "ch" )->value().c_str(), request->getParam( "idx" )->value().toInt() );
      if( reply.empty() )
        request->send( 400, "text/plain", "no such channel" );
      else
        sendText( request, "application/json", std::move( reply ) );
    });
    // Import of a Preset file into the active Preset (?preset=n: the Preset it was made against).
    server.on( "/matrix/import", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
    {
      char* body = (char*)request->_tempObject;  // freed by the request
      const bool hadBody = ( body != NULL );
      BodyResult res = bodyChunk( body, data, len, index, total, MATRIX_PRESET_MAX_BYTES );
      request->_tempObject = body;
      if( res == BODY_NO_MEMORY )
      {
        sendOutOfMemory( request );
        return;
      }
      if( res == BODY_REJECTED )
      {
        if( index == 0 || hadBody )  // answer once
          request->send( 413, "text/plain", "Bad or too large preset file" );
        return;
      }
      if( res != BODY_COMPLETE )
        return;
      if( !request->hasParam( "preset" ) )
      {
        request->send( 400, "text/plain", "missing preset" );
        return;
      }
      // in place: no copy of the body of up to MATRIX_PRESET_MAX_BYTES (bodyChunk() NUL-terminated it)
      const MatrixEditResult edit = matrixImport( body, request->getParam( "preset" )->value().toInt() );
      if( edit.ok() )
      {
        free( body );  // the Preset is applied: make room for the state
        request->_tempObject = NULL;
        std::string state = matrixState();
        if( state.empty() )  // out of memory, but the import stays: the page reads the state itself
          request->send( 200, "application/json", "" );
        else
          sendText( request, "application/json", std::move( state ) );
      }
      else
        request->send( matrixEditHttpStatus( edit.status ), "text/plain", edit.reason.c_str() );
      logHeap( "POST /matrix/import" );
    });
    // Clear of the active Preset back to the Baseline (?preset=n: the Preset it was asked for).
    server.on( "/matrix/clear", HTTP_POST, [](AsyncWebServerRequest *request )
    {
      if( !request->hasParam( "preset" ) )
      {
        request->send( 400, "text/plain", "missing preset" );
        return;
      }
      std::string state;
      const MatrixEditResult edit = matrixClear( request->getParam( "preset" )->value().toInt(), state );
      if( edit.ok() )
        sendText( request, "application/json", std::move( state ) );
      else
        request->send( matrixEditHttpStatus( edit.status ), "text/plain", edit.reason.c_str() );
      logHeap( "POST /matrix/clear" );
    });
    // Filter file import into one Channel: ?ch=bus|out&idx=n&preset=n, the file text as the body.
    // The request handler answers the bodies that never reach the body handler: an empty one, and
    // one the web server parsed as form data. For "text/plain" its "key=value" check depends on the
    // content (__is_param_char() evaluates its argument several times), so the page sends
    // application/octet-stream.
    server.on( "/matrix/filterfile", HTTP_POST, [](AsyncWebServerRequest *request)
    {
      if( request->contentLength() == 0 )
        filterFileImport( request, "", 0 );
      else if( hasFormParam( request ) )
        request->send( 415, "application/json",
                       filterFileErrorsJson( std::vector<std::string>( 1, FILTERFILE_BAD_TYPE ) ).c_str() );
    }, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
    {
      char* body = (char*)request->_tempObject;  // freed by the request
      const bool hadBody = ( body != NULL );
      BodyResult res = bodyChunk( body, data, len, index, total, FILTERFILE_MAX_BYTES );
      request->_tempObject = body;
      if( res == BODY_NO_MEMORY )
      {
        request->send( 503, "application/json",
                       filterFileErrorsJson( std::vector<std::string>( 1, OUT_OF_MEMORY ) ).c_str() );
        return;
      }
      if( res == BODY_REJECTED )
      {
        if( index == 0 || hadBody )  // answer once
          request->send( 413, "application/json",
                         filterFileErrorsJson( std::vector<std::string>( 1, FILTERFILE_TOO_LARGE ) ).c_str() );
        return;
      }
      if( res == BODY_COMPLETE )
        filterFileImport( request, body, total );
    });
    server.on( "/matrix", HTTP_GET, [](AsyncWebServerRequest *request )
    {
      sendText( request, "application/json", matrixState() );
      logHeap( "GET /matrix" );
    });
    server.on( "/matrix", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
    {
      std::shared_ptr<DynamicJsonDocument> doc = readJsonBody( request, data, len, index, total, 1024 );
      if( !doc )
        return;
      std::string state;
      const MatrixEditResult edit = matrixApply( doc->as<JsonObject>(), state );
      if( edit.ok() )
        sendText( request, "application/json", std::move( state ) );
      else
        request->send( matrixEditHttpStatus( edit.status ), "text/plain", edit.reason.c_str() );
    });
  }
  else if( SPIFFS.exists( "/dsp.html" ) )
    server.on( "/",          HTTP_GET, [](AsyncWebServerRequest *request ) { request->send( SPIFFS, "/dsp.html", "text/html" ); });
  else
    server.on( "/",          HTTP_GET, [](AsyncWebServerRequest *request ) { request->send_P( 200, "text/html", fallback_html ); });
  server.on( "/fallback",  HTTP_GET, [](AsyncWebServerRequest *request ) { request->send_P( 200, "text/html", fallback_html ); });
  server.on( "/dark.css",  HTTP_GET, [](AsyncWebServerRequest *request ) { request->send( SPIFFS, "/dark.css", "text/css" ); });
  server.on( "/aurora.js", HTTP_GET, [](AsyncWebServerRequest *request )
  { 
    if(SPIFFS.exists("/aurora.js"))
    {
      // if an uncompressed javascript file exist, return it
      // this is usefull for quicker debugging
      request->send( SPIFFS, "/aurora.js", "text/javascript" );
    }
    else
    {
      // return the compressed file which should be the default for release
      AsyncWebServerResponse* response = request->beginResponse(SPIFFS, "/aurora.jgz", "text/javascript");
      response->addHeader( "Content-Encoding", "gzip" );
      request->send( response );
    }
  });
  server.on( "/routing.html", HTTP_GET, [](AsyncWebServerRequest *request ) { Serial.println("/routing.html"); request->send( 200, "text/html", createInputRoutingPage(2).c_str() ); });
  server.on( "/chnames.html", HTTP_GET, [](AsyncWebServerRequest *request ) { Serial.println("/chanmes.html"); request->send( 200, "text/html", createChannelNamesPage().c_str() ); });
  server.on( "/input",        HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetInputJson(request); });
  server.on( "/hp",           HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetHpJson(request); });
  server.on( "/lshelv",       HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetLshelvJson(request); });
  server.on( "/peq",          HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetPeqJson(request); });
  server.on( "/peqbank",      HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetPeqBankJson(request); });
  server.on( "/hshelv",       HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetHshelvJson(request); });
  server.on( "/lp",           HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetLpJson(request); });
  server.on( "/phase",        HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetPhaseJson(request); });
  server.on( "/delay",        HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetDelayJson(request); });
  server.on( "/gain",         HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetGainJson(request); });
  server.on( "/xo",           HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetXoJson(request); });
  server.on( "/mvol",         HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetMasterVolumeJson(request); });
  server.on( "/preset",       HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetPresetJson(request); });
  server.on( "/config",       HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetConfigJson(request); });
  server.on( "/allinputs",    HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetAllInputsJson(request); });
  server.on( "/addoncfg",     HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetAddonConfigJson(request); });
  server.on( "/fir",          HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetFirJson(request); });
  server.on( "/idle",         HTTP_GET, [](AsyncWebServerRequest *request ) { request->send(200, "text/plain", i2cIdle() ? "1" : "0"); });
  // Heap readout for the device heap checks; "min" is the lowest free heap since boot.
  server.on( "/heap",         HTTP_GET, [](AsyncWebServerRequest *request )
  {
    char json[HEAP_READOUT_SIZE];
    heapJson( json, sizeof( json ), readHeap() );
    request->send( 200, "application/json", json );
  });
  server.on( "/allbyp",      HTTP_GET, [](AsyncWebServerRequest *request ) { request->send(200, "text/plain", handleGetAllBypJson()); });
  server.on( "/allfc",        HTTP_GET, [](AsyncWebServerRequest *request ) { request->send(200, "text/plain", handleGetAllFcJson()); });
  server.on( "/allnames",     HTTP_GET, [](AsyncWebServerRequest *request ) { request->send(200, "text/plain", handleGetAllNamesJson()); });
  server.on( "/preset.param", HTTP_GET, [](AsyncWebServerRequest *request )
  {
    Serial.println( "/preset.param" );
    if( isMatrixPlugin() )  // Export: the live Preset, with changes Autosave has not stored yet
    {
      std::string preset = matrixPresetJson();
      if( preset.empty() )
      {
        sendOutOfMemory( request );
        return;
      }
      AsyncWebServerResponse* response = beginTextResponse( request, "application/json", std::move( preset ) );
      response->addHeader( "Content-Disposition", "attachment; filename=\"preset-" + String( (char)( 'A' + currentPreset ) ) + ".json\"" );
      request->send( response );
      return;
    }
    request->send( SPIFFS, presetUsrparamFile[currentPreset], "application/octet-stream" );
  });
  server.on( "/spdifout",     HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetSpdifOutJson(request); });
  server.on( "/wificonfig",   HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetWifiConfigJson(request); });
  server.on( "/inputrouting", HTTP_GET, [](AsyncWebServerRequest *request ) { request->send(200, "text/plain", handleGetInputRoutingJson()); });
  server.on( "/vinput",       HTTP_GET, [](AsyncWebServerRequest *request ) { handleGetVirtualInputJson(request); });

  server.on( "/input", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostInputJson );
  });
  server.on( "/hp", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostHpJson );
  });
  server.on( "/lshelv", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostLshelvJson );
  });
  server.on( "/peq", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostPeqJson );
  });
  server.on( "/peqbank", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostPeqbankJson );
  });
  server.on( "/hshelv", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostHshelvJson );
  });
  server.on( "/lp", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostLpJson );
  });
  server.on( "/phase", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostPhaseJson );
  });
  server.on( "/delay", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostDelayJson );
  });
  server.on( "/gain", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostGainJson );
  });
  server.on( "/xo", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostXoJson );
  });
  server.on( "/mvol", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostMasterVolumeJson, 1024, validatePostMasterVolumeJson );
  });
  server.on( "/preset", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    std::shared_ptr<DynamicJsonDocument> doc = readJsonBody( request, data, len, index, total, 1024 );
    if( !doc )
      return;
    const char* bad = validatePostPresetJson( doc->as<JsonObject>() );
    if( bad )
    {
      request->send( 400, "text/plain", bad );
      return;
    }
    if( !matrixBeginPresetSwitch() )
    {
      request->send( 409, "text/plain", "preset switch in progress" );
      return;
    }
    if( !i2cPost( [doc]() { handlePostPresetJson( doc->as<JsonObject>() ); } ) )
    {
      matrixEndPresetSwitch();
      request->send( 503, "text/plain", "Busy" );
    }
    else
      request->send( 200, "text/plain", "" );
  });
  server.on( "/config", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostConfigJson );
  });
  server.on( "/store", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    // \TODO Client does not send any JSON data
    postJson( request, data, len, index, total, handlePostStore );
  });
  server.on( "/addoncfg", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    if( isMatrixPlugin() )
    {
      // Matrix Plugin: part of the active Preset, a live edit answered here, so an edit
      // during a Preset switch gets 409; autosaved, no DAC mute (ADR 0003).
      std::shared_ptr<DynamicJsonDocument> doc = readJsonBody( request, data, len, index, total, 1024 );
      if( !doc )
        return;
      if( Settings.addonid != ADDON_B )  // other Add-ons have nothing per Preset
      {
        request->send( 200, "text/plain", "" );
        return;
      }
      JsonObject root = doc->as<JsonObject>();
      const MatrixEditResult edit = matrixSetAddOn( addOnByte( root, 0 ), addOnByte( root, 1 ), addOnByte( root, 2 ) );
      request->send( matrixEditHttpStatus( edit.status ), "text/plain", edit.ok() ? "" : edit.reason.c_str() );
      return;
    }
    postJson( request, data, len, index, total, handlePostAddonConfigJson );
  });
  server.on( "/wifi", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostWifiConfigJson, 1024, validatePostWifiConfigJson );
  });
  server.on( "/apoff", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostApOffJson, 256, validatePostApOffJson );
  });
  server.on( "/pwdap", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    postJson( request, data, len, index, total, handlePostPasswordApJson, 1024, validatePostPasswordApJson );
  });
  server.on( "/upload", HTTP_POST, [](AsyncWebServerRequest *request){
    request->send(200, "text/plain", "OK");
    //AsyncWebServerResponse *response = request->beginResponse(200, "text/plain", "OK");
    //response->addHeader("Connection", "close");
    //request->send(response);
  }, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    handleFileUpload( request, data, len, index, total );
  });
  server.on( "/fir", HTTP_POST, [](AsyncWebServerRequest *request){
    request->send(200, "text/plain", "OK");
  }, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    handleIrUpload( request, data, len, index, total );
  });
  server.on( "/spdifout", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total)
  {
    postJson( request, data, len, index, total, handlePostSpdifOutJson );
  });
  server.on( "/firbypass", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total)
  {
    postJson( request, data, len, index, total, handlePostFirBypassJson );
  });
  server.on( "/chnames", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total)
  {
    postJson( request, data, len, index, total, handlePostNamesJson );
  });
  server.on( "/inputrouting", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total)
  {
    postJson( request, data, len, index, total, handlePostInputRoutingJson, 2048 );
  });
  server.on( "/vinput", HTTP_POST, [](AsyncWebServerRequest *request){}, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total)
  {
    postJson( request, data, len, index, total, handlePostVirtualInputJson );
  });

  //--- webOTA stuff ---
  server.on( "/webota", HTTP_GET, [](AsyncWebServerRequest *request ) { request->send_P( 200, "text/html", webota_html ); });
  server.on( "/update", HTTP_POST, [](AsyncWebServerRequest *request){
    request->send(200, "text/plain", "OK");
    //AsyncWebServerResponse *response = request->beginResponse(200, "text/plain", "OK");
    //response->addHeader("Connection", "close");
    //request->send(response);
  }, NULL, [](AsyncWebServerRequest* request, uint8_t* data, size_t len, size_t index, size_t total )
  {
    if(!index)
    {
      Serial.println(F("POST /update"));
      bool formatted = SPIFFS.format();
      if(formatted)
        Serial.println(F("Success formatting"));
      else
        Serial.println(F("[ERROR] Failed while formatting"));
      Serial.setDebugOutput(true);
      if( !Update.begin() )
        Update.printError(Serial);
    }

    if( len > 0 )
    {
      if( Update.write( data, len ) != len )
        Update.printError(Serial);
    }

    Serial.print( "." );

    if( index + len >= total )
    {
      if( Update.end(true) )
        Serial.printf( "Update Success: %u\nPlease reboot\n", total );
      else
        Update.printError( Serial );

      Serial.setDebugOutput( false );
    }

  });

  // Connectivity checks of phones/PCs (DNS sends every name here)
  server.onNotFound([](AsyncWebServerRequest *request){
    const CaptiveAnswer* a = captiveAnswer( request->url().c_str() );
    if( a )
      request->send( a->status, a->type, a->body );
    else
      request->send( 404 );
  });
}
