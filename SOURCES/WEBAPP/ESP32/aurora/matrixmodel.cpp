#include <math.h>
#include <string.h>
#include <stdio.h>
#include <new>

#include "matrixmodel.h"
#include "AudioFilterFactory.h"
#include "jsonscan.h"
#include "filterfile.h"  // FilterFileRow only: no link dependency

static std::string toString( const JsonDocument& doc );

static const int kPresetVersion = 5;  // 4: Input 3/4, 5: Links replace Link groups; older files are not read

bool parseChannelKind( const char* ch, MatrixChannelKind& kind )
{
  if( !ch )
    return false;
  if( strcmp( ch, "bus" ) == 0 )
    kind = MATRIX_BUS;
  else if( strcmp( ch, "out" ) == 0 )
    kind = MATRIX_OUT;
  else
    return false;
  return true;
}

const char* channelKindName( MatrixChannelKind kind )
{
  return kind == MATRIX_BUS ? "bus" : "out";
}

/*! Add-on B config [addr, reg, data] (bytes 0-255) of a patch or a Preset file; NULL or the reason. */
static const char* readAddOn( JsonArray i2c, MatrixAddOn& cfg )
{
  if( i2c.size() != 3 )
    return "addon needs i2c [addr, reg, data]";
  uint8_t v[3];
  for( int i = 0; i < 3; i++ )
  {
    if( !i2c[i].is<long>() || i2c[i].as<long>() < 0 || i2c[i].as<long>() > 255 )
      return "addon i2c bytes must be 0-255";
    v[i] = (uint8_t)i2c[i].as<long>();
  }
  cfg = { true, v[0], v[1], v[2] };
  return NULL;
}
static const float kSampleRate = MATRIX_SAMPLE_RATE;
static const float kFreqMin = 20.0f, kFreqMax = 20000.0f;
static const float kQMin = 0.1f, kQMax = 20.0f;
static const float kPeqGainMin = -24.0f, kPeqGainMax = 24.0f;
static const float kSlopeMin = 0.1f, kSlopeMax = 1.0f;
static const float kGainMin = MATRIX_GAIN_MIN_DB;
static const float kGainMax = MATRIX_GAIN_MAX_DB;
static const uint32_t kPortAnalog = 0, kPortUsb = 1, kPortExp = 2, kPortSpdif = 4, kPortOut = 5;

//==============================================================================
/*! The Link aspects by MatrixLinkAspect: JSON key and the sides that offer them. */
struct LinkAspectInfo
{
  const char* key;
  bool onBus, onOut;
};
static const LinkAspectInfo kLinkAspects[MATRIX_ASPECT_COUNT] = {
  { "mute", true, true },
  { "filters", true, true },
  { "gain", true, true },
  { "delay", false, true },
  { "polarity", false, true },
};

static int aspectFromKey( const char* key )
{
  for( int a = 0; key && a < MATRIX_ASPECT_COUNT; a++ )
    if( strcmp( key, kLinkAspects[a].key ) == 0 )
      return a;
  return -1;
}

static const char* sideNoun( MatrixChannelKind side )
{
  return side == MATRIX_BUS ? "Input" : "Output";
}

/*! The first key of o that a filter-only Input channel lacks (ADR 0007), NULL if none. */
static const char* gainBlockKey( JsonObject o )
{
  static const char* const kKeys[] = { "source", "mute", "gain", "gainBypass" };
  for( const char* k : kKeys )
    if( o.containsKey( k ) )
      return k;
  return NULL;
}

//==============================================================================
/*! Selectable Sources: Analog 1-8, USB 1-8, Exp 1-8, SPDIF L/R. The ESP32 mux
 *  group exists on the DSP but is not offered.
 */
static uint32_t sourceCode( int n )
{
  if( n < 8 )  return ( kPortAnalog << 16 ) | n;
  if( n < 16 ) return ( kPortUsb << 16 ) | ( n - 8 );
  if( n < 24 ) return ( kPortExp << 16 ) | ( n - 16 );
  return ( kPortSpdif << 16 ) | ( n - 24 );
}
static const int kNumSources = 26;

static bool sourceValid( long sel )
{
  for( int n = 0; n < kNumSources; n++ )
    if( (long)sourceCode( n ) == sel )
      return true;
  return false;
}

static std::string sourceName( int n )
{
  char buf[16];
  if( n < 8 )       snprintf( buf, sizeof( buf ), "Analog %d", n + 1 );
  else if( n < 16 ) snprintf( buf, sizeof( buf ), "USB %d", n - 7 );
  else if( n < 24 ) snprintf( buf, sizeof( buf ), "Exp %d", n - 15 );
  else              snprintf( buf, sizeof( buf ), n == 24 ? "SPDIF L" : "SPDIF R" );
  return buf;
}

//==============================================================================
/*! SPDIF out pairs: Analog, USB and Exp pairs 1+2..7+8, SPDIF in, Output pairs. The code is
 *  that of the left channel; the right one is the next channel of the same port.
 */
static const int kNumSpdifSrcPairs = 13;

static uint32_t spdifPairCode( int n )
{
  if( n < 4 )  return ( kPortAnalog << 16 ) | ( 2 * n );
  if( n < 8 )  return ( kPortUsb << 16 ) | ( 2 * ( n - 4 ) );
  if( n < 12 ) return ( kPortExp << 16 ) | ( 2 * ( n - 8 ) );
  if( n < 13 ) return ( kPortSpdif << 16 );
  return ( kPortOut << 16 ) | ( 2 * ( n - 13 ) );
}

static std::string spdifPairName( int n )
{
  char buf[16];
  if( n < 12 )      snprintf( buf, sizeof( buf ), "%s %d+%d", n < 4 ? "Analog" : n < 8 ? "USB" : "Exp", 2 * ( n % 4 ) + 1, 2 * ( n % 4 ) + 2 );
  else if( n < 13 ) snprintf( buf, sizeof( buf ), "SPDIF In" );
  else              snprintf( buf, sizeof( buf ), "Output %d+%d", 2 * ( n - 13 ) + 1, 2 * ( n - 13 ) + 2 );
  return buf;
}

static bool spdifPairValid( long sel, int nout )
{
  for( int n = 0; n < kNumSpdifSrcPairs + nout / 2; n++ )
    if( (long)spdifPairCode( n ) == sel )
      return true;
  return false;
}

//==============================================================================
static MatrixCoef passthroughCoef( void )
{
  MatrixCoef c ={ { 1, 0, 0 }, { 1, 0, 0 } };
  return c;
}

//==============================================================================
static const char* const kTypeNames[] = { "peq", "hp", "lp", "lshelf", "hshelf", "phase" };
static const int kNumTypes = 6;
static const int kMaxOrder = 8;

/*! Index of a type name, -1 for NULL or an unknown name. */
static int typeFromName( const char* name )
{
  for( int k = 0; name && k < kNumTypes; k++ )
    if( strcmp( name, kTypeNames[k] ) == 0 )
      return k;
  return -1;
}

/*! Butterworth order n = ceil(n/2) biquads, Linkwitz-Riley order n = n/2, the rest 1. */
int MatrixModel::cost( const Slot& s )
{
  if( s.type != SLOT_HP && s.type != SLOT_LP )
    return 1;
  return s.lr ? s.order / 2 : ( s.order + 1 ) / 2;
}

static bool orderValid( bool lr, int order )
{
  return lr ? ( order == 2 || order == 4 || order == 8 ) : ( order >= 1 && order <= kMaxOrder );
}

/*! The selectable types and orders: PEQ, low shelf, high shelf, Phase, then HP and LP with
 *  Butterworth 1-8 and Linkwitz-Riley 2, 4, 8. */
int MatrixModel::choiceCount( void )
{
  return 4 + 2 * ( kMaxOrder + 3 );
}

MatrixModel::Slot MatrixModel::choice( int n )
{
  Slot s = { false, SLOT_PEQ, false, 2, 1000.0f, 1.0f, 0.0f, 1.0f };
  if( n < 4 )
  {
    static const SlotType t[4] = { SLOT_PEQ, SLOT_LSHELF, SLOT_HSHELF, SLOT_PHASE };
    s.type = t[n];
    return s;
  }
  n -= 4;
  s.type = n < kMaxOrder + 3 ? SLOT_HP : SLOT_LP;
  n %= kMaxOrder + 3;
  s.lr = ( n >= kMaxOrder );
  s.order = s.lr ? 2 << ( n - kMaxOrder ) : n + 1;
  return s;
}

/*! Shared final Slot rules, after either a partial edit or a complete preset Slot
 *  has been parsed. Non-crossover design/order are compatibility input and are
 *  normalized away; the returned field names let the live editor keep its
 *  specific rejection reasons while preset loading keeps its single reason. */
/*! The first of freq, q, gain, slope outside its range, else NULL. */
const char* MatrixModel::paramOutOfRange( const Slot& s )
{
  if( !( s.freq >= kFreqMin && s.freq <= kFreqMax ) )
    return "freq";
  if( !( s.q >= kQMin && s.q <= kQMax ) )
    return "q";
  if( !( s.gain >= kPeqGainMin && s.gain <= kPeqGainMax ) )
    return "gain";
  if( !( s.slope >= kSlopeMin && s.slope <= kSlopeMax ) )
    return "slope";
  return NULL;
}

const char* MatrixModel::normalizeSlot( Slot& s )
{
  if( s.type < SLOT_PEQ || s.type > SLOT_PHASE )
    return "type";
  if( s.type != SLOT_HP && s.type != SLOT_LP )
  {
    s.lr = false;
    s.order = 1;
  }
  const char* param = paramOutOfRange( s );
  if( param )
    return param;
  if( ( s.type == SLOT_HP || s.type == SLOT_LP ) && !orderValid( s.lr, s.order ) )
    return "order";
  return NULL;
}

int MatrixModel::used( const Channel& c )
{
  int n = 0;
  for( size_t i = 0; i < c.slots.size(); i++ )
    n += cost( c.slots[i] );
  return n;
}

/*! The biquads of one Slot (cost() of them, at most 4): the Filter file formulas in double,
 *  rounded to float here (docs/filter-file.md). */
int MatrixModel::slotCoefs( const Slot& s, Coef* out )
{
  typedef AudioFilterFactory F;
  F::Biquad secs[4];
  int n = 1;
  switch( s.type )
  {
  case SLOT_PEQ:    secs[0] = F::peq( s.freq, s.gain, s.q, kSampleRate ); break;
  case SLOT_LSHELF: secs[0] = F::lowShelf( s.freq, s.gain, s.slope, kSampleRate ); break;
  case SLOT_HSHELF: secs[0] = F::highShelf( s.freq, s.gain, s.slope, kSampleRate ); break;
  case SLOT_PHASE:  secs[0] = F::phase( s.freq, s.q, kSampleRate ); break;
  case SLOT_HP:
  case SLOT_LP:
    n = s.lr ? F::linkwitzRiley( secs, s.type == SLOT_HP, s.order, s.freq, kSampleRate )
             : F::butterworth( secs, s.type == SLOT_HP, s.order, s.freq, kSampleRate );
    break;
  }
  float a[12], b[12];
  F::toDsp( secs, n, a, b );
  for( int k = 0; k < n; k++ )
    for( int j = 0; j < 3; j++ )
    {
      out[k].a[j] = a[3 * k + j];
      out[k].b[j] = b[3 * k + j];
    }
  return n;
}

/*! The Slots packed onto the biquads in order; unused and bypassed stages are passthrough. */
void MatrixModel::stages( const Channel& c, std::vector<Coef>& out ) const
{
  out.assign( nbiquad_, passthroughCoef() );
  int at = 0;
  for( size_t i = 0; i < c.slots.size() && at < nbiquad_; i++ )
  {
    Coef sc[4];
    const int n = slotCoefs( c.slots[i], sc );
    for( int k = 0; k < n && at + k < nbiquad_; k++ )
      if( !c.slots[i].bypass )
        out[at + k] = sc[k];
    at += n;
  }
}

/*! Writes the biquads that differ from prev (all of them if prev is NULL). */
void MatrixModel::writeStages( MatrixChannelKind kind, int idx, const Channel& c, const Channel* prev )
{
  std::vector<Coef> now, before;
  stages( c, now );
  if( prev )
    stages( *prev, before );
  for( int s = 0; s < nbiquad_; s++ )
    if( !prev || memcmp( &now[s], &before[s], sizeof( Coef ) ) != 0 )
      port_.writeBiquad( kind, idx, s, now[s].a, now[s].b );
}

/*! True if the edit rewrites any biquad: a new coefficient on running filter state can click,
 *  and a multi-biquad rewrite would briefly run a mix of old and new Slots
 *  (spec "Live apply", user story 37; ticket 29). */
bool MatrixModel::needsRamp( const Channel& before, const Channel& after ) const
{
  std::vector<Coef> was, now;
  stages( before, was );
  stages( after, now );
  for( int s = 0; s < nbiquad_; s++ )
    if( memcmp( &was[s], &now[s], sizeof( Coef ) ) != 0 )
      return true;
  return false;
}

/*! Slot edit of a patch; changes only c, and only if it returns "". */
std::string MatrixModel::applySlot( JsonObject op, Channel& c ) const
{
  const char* name = op["op"].as<const char*>();
  if( !name )
    return "missing slot op";
  const bool add = ( strcmp( name, "add" ) == 0 );
  if( !add && strcmp( name, "del" ) != 0 && strcmp( name, "set" ) != 0 )
    return "unknown slot op";

  int at = -1;
  if( !add )
  {
    if( !op["i"].is<int>() || op["i"].as<int>() < 0 || op["i"].as<int>() >= (int)c.slots.size() )
      return "no such slot";
    at = op["i"].as<int>();
  }
  if( strcmp( name, "del" ) == 0 )
  {
    c.slots.erase( c.slots.begin() + at );  // the following Slots close the gap
    return "";
  }
  return editSlot( op, c, at );
}

/*! The fields of a Slot edit (type, design, order, freq, q, gain, slope, bypass) on Slot at, or on
 *  a new Slot appended for at = -1; changes only c, and only if it returns "". */
std::string MatrixModel::editSlot( JsonObject op, Channel& c, int at ) const
{
  const bool add = ( at < 0 );
  Slot s = add ? choice( 0 ) : c.slots[at];
  const struct { const char* key; float* v; } nums[] = {
    { "freq", &s.freq }, { "q", &s.q }, { "gain", &s.gain }, { "slope", &s.slope } };
  for( size_t k = 0; k < 4; k++ )
  {
    if( !op.containsKey( nums[k].key ) )
      continue;
    if( !op[nums[k].key].is<float>() )
      return std::string( nums[k].key ) + " must be a number";
    *nums[k].v = op[nums[k].key].as<float>();
    // range per number as it is read: the established first error of an edit
    const char* param = paramOutOfRange( s );
    if( param )
      return std::string( param ) + " out of range";
  }
  if( op.containsKey( "bypass" ) )
  {
    if( !op["bypass"].is<bool>() )
      return "bypass must be true or false";
    s.bypass = op["bypass"].as<bool>();
  }
  if( op.containsKey( "type" ) )
  {
    const int k = typeFromName( op["type"].as<const char*>() );
    if( k < 0 )
      return "no such slot type";
    if( !add && k != (int)s.type )  // a hidden design/order of the old type must not carry over
    {
      s.lr = false;
      s.order = 1;
    }
    s.type = (SlotType)k;
  }
  if( op.containsKey( "design" ) )
  {
    const char* d = op["design"].as<const char*>();
    if( !d || ( strcmp( d, "bw" ) != 0 && strcmp( d, "lr" ) != 0 ) )
      return "design must be bw or lr";
    s.lr = ( strcmp( d, "lr" ) == 0 );
  }
  if( op.containsKey( "order" ) )
  {
    if( !op["order"].is<int>() )
      return "order must be a number";
    s.order = op["order"].as<int>();
  }
  const char* invalid = normalizeSlot( s );
  if( invalid )
  {
    if( strcmp( invalid, "order" ) == 0 )
      return s.lr ? "Linkwitz-Riley order must be 2, 4 or 8" : "Butterworth order must be 1 to 8";
    return std::string( invalid ) + " out of range";
  }
  if( used( c ) - ( add ? 0 : cost( c.slots[at] ) ) + cost( s ) > nbiquad_ )
    return add ? "no biquads left" : "not enough biquads left";
  if( add )
    c.slots.push_back( s );
  else
    c.slots[at] = s;
  return "";
}

//==============================================================================
MatrixModel::MatrixModel( MatrixPort& port, int nbus, int nout, int nbiquad, int maxDelay, int nbusGain )
  : port_( port ), nbus_( nbus < MATRIX_MAX_BUS ? nbus : MATRIX_MAX_BUS ),
    nout_( nout < MATRIX_MAX_OUT ? nout : MATRIX_MAX_OUT ), nbiquad_( nbiquad > 0 ? nbiquad : 0 ),
    nbusGain_( nbusGain < 0 || nbusGain > nbus_ ? nbus_ : nbusGain ),
    maxDelay_( maxDelay > 0 && maxDelay < MATRIX_MAX_DELAY_SAMPLES ? maxDelay : MATRIX_MAX_DELAY_SAMPLES ),
    spdif_( 0 ), dirty_( false ), lastChange_( 0 ), presetSwitching_( false ), preset_( 0 )
{
  undo_.valid = false;
  addOn_ = MatrixAddOn();
  reset();
}

void MatrixModel::busLabel( int bus, char* buf, size_t size ) const
{
  const int f = followed( bus );
  if( f < 0 ) snprintf( buf, size, "Input %d", bus + 1 );
  else snprintf( buf, size, "Input %d.%d", f + 1, ( bus - nbusGain_ ) / nbusGain_ + 1 );
}

std::string MatrixModel::label( MatrixChannelKind kind, int idx ) const
{
  char buf[32];  // "Input %d.%d" fits 29 chars
  if( kind == MATRIX_BUS ) busLabel( idx, buf, sizeof( buf ) );
  else snprintf( buf, sizeof( buf ), "Output %d", idx + 1 );
  return buf;
}

// A name as compared for uniqueness: without leading and trailing spaces, ASCII lower case.
static std::string nameKey( const std::string& s )
{
  size_t b = 0, e = s.size();
  while( b < e && s[b] == ' ' ) b++;
  while( e > b && s[e - 1] == ' ' ) e--;
  std::string k = s.substr( b, e - b );
  for( size_t i = 0; i < k.size(); i++ )
    if( k[i] >= 'A' && k[i] <= 'Z' ) k[i] = (char)( k[i] - 'A' + 'a' );
  return k;
}

std::string MatrixModel::shownName( MatrixChannelKind kind, int idx, const Channel& c ) const
{
  return nameKey( c.name ).empty() ? label( kind, idx ) : c.name;
}

std::string MatrixModel::nameClash( MatrixChannelKind kind, const Channel* list, int idx, const std::string& name ) const
{
  const std::string mine = nameKey( name ).empty() ? label( kind, idx ) : name;
  const std::string key = nameKey( mine );
  for( int j = 0; j < channelCount( kind ); j++ )
  {
    if( j == idx )
      continue;
    const std::string other = label( kind, j );
    const std::string shown = shownName( kind, j, list[j] );
    if( key != nameKey( other ) && key != nameKey( shown ) )
      continue;
    std::string holder = other;
    if( nameKey( shown ) != nameKey( other ) )
      holder += " (" + shown + ")";
    return "the name \"" + mine + "\" is already taken by " + holder;
  }
  return "";
}

// The number of a name like "Woofer (2)" and its base "Woofer"; 0 and the whole name (without
// surrounding spaces) if it has none. At most 3 digits, no leading zero.
static int nameNumber( const std::string& name, std::string& base )
{
  size_t b = 0, e = name.size();
  while( b < e && name[b] == ' ' ) b++;
  while( e > b && name[e - 1] == ' ' ) e--;
  base = name.substr( b, e - b );
  if( base.empty() || base[base.size() - 1] != ')' )
    return 0;
  const size_t close = base.size() - 1;
  size_t digits = close;
  while( digits > 0 && base[digits - 1] >= '0' && base[digits - 1] <= '9' ) digits--;
  if( digits == close || close - digits > 3 || base[digits] == '0' || digits < 3 || base[digits - 1] != '(' || base[digits - 2] != ' ' )
    return 0;
  const int n = atoi( base.c_str() + digits );
  base.resize( digits - 2 );
  return n;
}

// "base (n)", the base cut at a whole UTF-8 character to fit MATRIX_NAME_LEN bytes.
static std::string numberedName( std::string base, int n )
{
  char suffix[16];
  snprintf( suffix, sizeof( suffix ), " (%d)", n );
  const size_t room = MATRIX_NAME_LEN - strlen( suffix );
  if( base.size() > room )
  {
    size_t cut = room;
    while( cut > 0 && ( (unsigned char)base[cut] & 0xC0 ) == 0x80 ) cut--;
    base.resize( cut );
    while( !base.empty() && base[base.size() - 1] == ' ' ) base.resize( base.size() - 1 );
  }
  return base + suffix;
}

// n if name is "base (n)", also with the base cut to fit, else 0.
static int familyNumber( const std::string& name, const std::string& base )
{
  std::string own;
  const int n = nameNumber( name, own );
  return n > 0 && nameKey( name ) == nameKey( numberedName( base, n ) ) ? n : 0;
}

std::string MatrixModel::nextNumberedName( MatrixChannelKind kind, int idx, const std::string& base, bool first ) const
{
  const Channel* list = channels( kind );
  int top = 1;
  bool oneTaken = false;
  for( int j = 0; j < channelCount( kind ); j++ )
  {
    const int n = j == idx ? 0 : familyNumber( list[j].name, base );
    if( n > top ) top = n;
    if( n == 1 ) oneTaken = true;
  }
  int n = first && !oneTaken ? 1 : top + 1;
  std::string name = numberedName( base, n );
  while( !nameClash( kind, list, idx, name ).empty() )  // past the 3 digits nameNumber() reads
    name = numberedName( base, ++n );
  return name;
}

void MatrixModel::numberDuplicates( MatrixChannelKind kind, int last )
{
  Channel* list = channels( kind );
  const int count = channelCount( kind );
  int order[MATRIX_MAX_BUS > MATRIX_MAX_OUT ? MATRIX_MAX_BUS : MATRIX_MAX_OUT];
  int n = 0;
  for( int i = 0; i < count; i++ )
    if( i != last ) order[n++] = i;
  if( last >= 0 ) order[n++] = last;

  // Decided on the names as imported, before the first one changes.
  enum { KEEP, FIRST, NEXT } what[sizeof( order ) / sizeof( order[0] )];
  for( int k = 0; k < count; k++ )
  {
    const int i = order[k];
    const std::string key = nameKey( shownName( kind, i, list[i] ) );
    what[k] = KEEP;
    if( key == nameKey( label( kind, i ) ) || ( last >= 0 && key != nameKey( list[last].name ) )
        || nameClash( kind, list, i, list[i].name ).empty() )
      continue;
    bool later = false;  // not the first holder of the name
    for( int j = 0; j < count; j++ )
      if( j != i && key == nameKey( label( kind, j ) ) ) later = true;
    for( int m = 0; m < k; m++ )
      if( key == nameKey( shownName( kind, order[m], list[order[m]] ) ) ) later = true;
    std::string base;
    const bool numbered = nameNumber( list[i].name, base ) > 0;
    what[k] = later ? NEXT : numbered ? KEEP : FIRST;
  }
  for( int k = 0; k < count; k++ )
  {
    if( what[k] == KEEP )
      continue;
    std::string base;
    nameNumber( list[order[k]].name, base );
    list[order[k]].name = nextNumberedName( kind, order[k], base, what[k] == FIRST );
  }
}

void MatrixModel::importName( MatrixChannelKind kind, int idx, const std::string& name )
{
  Channel* list = channels( kind );
  const std::string current = list[idx].name;
  std::string base;
  const int number = nameNumber( name, base );
  const bool taken = !nameClash( kind, list, idx, name ).empty();
  bool family = false;  // another Channel is "base (n)"
  for( int j = 0; j < channelCount( kind ); j++ )
    if( j != idx && familyNumber( list[j].name, base ) ) family = true;
  if( !taken && ( number > 0 || !family || nameKey( name ) == nameKey( current ) ) )
  {
    list[idx].name = name;
    return;
  }
  if( familyNumber( current, base ) && nameClash( kind, list, idx, current ).empty() )
    return;  // the same file again: the Channel keeps its number
  list[idx].name = name;
  if( taken )
    numberDuplicates( kind, idx );
  else
    list[idx].name = nextNumberedName( kind, idx, base, false );
}

void MatrixModel::reset( void )
{
  spdif_ = spdifPairCode( 0 );
  name_.clear();
  links_[MATRIX_BUS].clear();
  links_[MATRIX_OUT].clear();
  for( int b = 0; b < nbus_; b++ )
  {
    char buf[16];
    busLabel( b, buf, sizeof( buf ) );
    bus_[b].name = buf;
    bus_[b].mute = false;
    bus_[b].gain = 0.0f;
    bus_[b].gainBypass = false;
    bus_[b].polarity = false;
    bus_[b].delay = 0;
    bus_[b].delayBypass = false;
    bus_[b].sel = filterOnly( b ) ? 0 : (int)sourceCode( b );  // Analog 1, Analog 2; none for Input 3/4
    bus_[b].slots.clear();
  }
  for( int o = 0; o < nout_; o++ )
  {
    char buf[16];
    snprintf( buf, sizeof( buf ), "Output %d", o + 1 );
    out_[o].name = buf;
    out_[o].mute = true;
    out_[o].gain = 0.0f;
    out_[o].gainBypass = false;
    out_[o].polarity = false;
    out_[o].delay = 0;
    out_[o].delayBypass = false;
    out_[o].sel = 0;  // Bus 1
    out_[o].slots.clear();
  }
}

void MatrixModel::saveUndo( void )
{
  undo_.valid = true;
  undo_.spdif = spdif_;
  undo_.addOn = addOn_;
  undo_.name = name_;
  undo_.links[MATRIX_BUS] = links_[MATRIX_BUS];
  undo_.links[MATRIX_OUT] = links_[MATRIX_OUT];
  for( int b = 0; b < nbus_; b++ ) undo_.bus[b] = bus_[b];
  for( int o = 0; o < nout_; o++ ) undo_.out[o] = out_[o];
  undo_.dirty = dirty_;
  undo_.lastChange = lastChange_;
}

void MatrixModel::loadDefaults( MatrixRampSet* ramp )
{
  resetTo( ramp, false );
}

void MatrixModel::writeBaseline( void )
{
  reset();
  undo_.valid = false;
  dirty_ = false;
  applyAll();
}

void MatrixModel::switchToDefaults( const MatrixAddOn* addOn, bool dip )
{
  resetTo( NULL, true, addOn, dip );
}

void MatrixModel::resetTo( MatrixRampSet* ramp, bool shared, const MatrixAddOn* addOn, bool dip )
{
  Snapshot before;
  snapshot( before );
  const uint32_t spdifBefore = spdif_;
  reset();
  undo_.valid = false;
  dirty_ = false;
  writeDiff( before, spdifBefore, ramp, shared, addOn, dip );
}

double MatrixModel::linear( const Channel& c ) const
{
  return c.mute ? 0.0 : c.gainBypass ? 1.0 : pow( 10.0, c.gain / 20.0 );
}

/*! Channel n (Input channels first, then Output channels) before and now. */
MatrixModel::ChannelDiff MatrixModel::diffAt( const Snapshot& before, int n ) const
{
  if( n < nbus_ )
    return { MATRIX_BUS, n, before.bus[n], bus_[n] };
  return { MATRIX_OUT, n - nbus_, before.out[n - nbus_], out_[n - nbus_] };
}

/*! The route or Source, polarity and delay writes of a Channel that differ (not gain, not biquads). */
void MatrixModel::writeBlocks( const ChannelDiff& d )
{
  if( d.now.sel != d.was.sel && !filterOnly( d.kind, d.idx ) )
  {
    if( d.kind == MATRIX_BUS ) port_.writeSource( d.idx, (uint32_t)d.now.sel ); else port_.writeRoute( d.idx, d.now.sel );
  }
  if( d.kind == MATRIX_OUT )
  {
    if( d.now.polarity != d.was.polarity ) port_.writePolarity( d.idx, d.now.polarity );
    if( ( d.now.delayBypass ? 0 : d.now.delay ) != ( d.was.delayBypass ? 0 : d.was.delay ) )
      port_.writeDelay( d.idx, d.now.delayBypass ? 0 : d.now.delay );
  }
}

/*! The Channels (Input channels first, then Output channels) whose gain ramps around the
 *  difference to the snapshot: a Channel with a gain block that switches its route or Source or
 *  rewrites any biquad, and an Output channel routed (before or now) from a filter-only Input
 *  channel that rewrites any biquad. That Input channel has no gain block to ramp (ADR 0007);
 *  ramping the Input channel it follows would also silence the Output channels routed from that
 *  one, which don't get its filters. */
void MatrixModel::rampChannels( const Snapshot& before, bool marked[] ) const
{
  bool rewrites[MATRIX_MAX_BUS];
  for( int b = 0; b < nbus_; b++ )
    rewrites[b] = filterOnly( b ) && needsRamp( before.bus[b], bus_[b] );
  for( int n = 0; n < nbus_ + nout_; n++ )
  {
    const ChannelDiff d = diffAt( before, n );
    marked[n] = !filterOnly( d.kind, d.idx ) && ( d.now.sel != d.was.sel || needsRamp( d.was, d.now ) );
    if( d.kind == MATRIX_OUT )
    {
      const int from[2] = { routeBus( d.was.sel ), routeBus( d.now.sel ) };
      for( int k = 0; k < 2; k++ )
        if( from[k] >= 0 && from[k] < nbus_ && rewrites[from[k]] )
          marked[n] = true;
    }
  }
}

/*! Writes what differs from the snapshot. The audible Channels of rampChannels() ramp
 *  together: all down, one wait, every write, all up. */
void MatrixModel::writeChanges( const Snapshot& before )
{
  bool ramp[MATRIX_MAX_BUS + MATRIX_MAX_OUT];
  bool anyRamp = false;
  rampChannels( before, ramp );
  for( int n = 0; n < nbus_ + nout_; n++ )
  {
    const ChannelDiff d = diffAt( before, n );
    ramp[n] = ramp[n] && linear( d.now ) != 0.0;
    if( ramp[n] )
    {
      port_.writeGain( d.kind, d.idx, 0.0 );
      anyRamp = true;
    }
  }
  if( anyRamp )
    port_.waitMs( MATRIX_RAMP_MS );
  for( int n = 0; n < nbus_ + nout_; n++ )
  {
    const ChannelDiff d = diffAt( before, n );
    if( !ramp[n] && !filterOnly( d.kind, d.idx ) && linear( d.now ) != linear( d.was ) )
      port_.writeGain( d.kind, d.idx, linear( d.now ) );
    writeBlocks( d );
    bool slotsChanged = d.now.slots.size() != d.was.slots.size();
    for( size_t i = 0; !slotsChanged && i < d.now.slots.size(); i++ )
    {
      const Slot& a = d.now.slots[i]; const Slot& b = d.was.slots[i];
      slotsChanged = a.bypass != b.bypass || a.type != b.type || a.lr != b.lr || a.order != b.order
        || a.freq != b.freq || a.q != b.q || a.gain != b.gain || a.slope != b.slope;
    }
    if( slotsChanged ) writeStages( d.kind, d.idx, d.now, &d.was );
  }
  for( int n = 0; n < nbus_ + nout_; n++ )
  {
    const ChannelDiff d = diffAt( before, n );
    if( ramp[n] ) port_.writeGain( d.kind, d.idx, linear( d.now ) );
  }
}

/*! Preset load: writes every block that differs from the snapshot. The Channels of
 *  rampChannels() form the ramp set; their gain write (if it differs) comes last, so a
 *  ramp around these writes ends with it. shared: the
 *  Preset switch's shared ramp around the difference: every marked Channel that was
 *  audible goes down to 0 first, one wait, the difference, then every marked Channel
 *  that is audible after the load goes up to its gain. dip (shared only): every Output
 *  channel is marked too, the wait always comes, and the silence is held for MATRIX_DIP_MS
 *  before the ramp up. */
void MatrixModel::writeDiff( const Snapshot& before, uint32_t spdifBefore, MatrixRampSet* ramp, bool shared,
                             const MatrixAddOn* addOn, bool dip )
{
  bool marked[MATRIX_MAX_BUS + MATRIX_MAX_OUT];
  dip = dip && shared;
  bool anyDown = dip;
  rampChannels( before, marked );
  if( dip )
  {
    for( int n = nbus_; n < nbus_ + nout_; n++ )
      marked[n] = true;
    port_.startHold();
  }
  const int total = nbus_ + nout_;
  // dip: the ramps take the Outputs first, so their silence starts and ends whatever Buses differ
  const int first = dip ? nbus_ : 0;
  for( int k = 0; k < total; k++ )
  {
    const int n = ( k + first ) % total;
    const ChannelDiff d = diffAt( before, n );
    if( shared && marked[n] && linear( d.was ) != 0.0 )
    {
      port_.writeGain( d.kind, d.idx, 0.0 );
      anyDown = true;
    }
  }
  if( anyDown )
    port_.waitMs( MATRIX_RAMP_MS );

  for( int n = 0; n < nbus_ + nout_; n++ )
  {
    const ChannelDiff d = diffAt( before, n );
    if( !marked[n] && !filterOnly( d.kind, d.idx ) && linear( d.now ) != linear( d.was ) )
      port_.writeGain( d.kind, d.idx, linear( d.now ) );
    writeBlocks( d );
    writeStages( d.kind, d.idx, d.now, &d.was );
  }
  if( spdif_ != spdifBefore )
    port_.writeSpdifOut( spdif_, spdif_ + 1 );
  if( addOn && addOn->set && *addOn != addOn_ )
  {
    addOn_ = *addOn;
    port_.writeAddOn( addOn_ );
  }
  if( dip )
    port_.endHold( MATRIX_DIP_MS );
  MatrixRampSet set;
  for( int k = 0; k < total; k++ )
  {
    const int n = ( k + first ) % total;
    if( !marked[n] )
      continue;
    const ChannelDiff d = diffAt( before, n );
    const double gain = linear( d.now );
    set.push_back( { d.kind, d.idx, gain } );
    // shared: the ramp down already left a now-silent Channel at 0; plain: only a changed gain
    if( shared ? gain != 0.0 : gain != linear( d.was ) )
      port_.writeGain( d.kind, d.idx, gain );
  }
  if( ramp )
    ramp->swap( set );
}

void MatrixModel::snapshot( Snapshot& s ) const
{
  for( int b = 0; b < nbus_; b++ ) s.bus[b] = bus_[b];
  for( int o = 0; o < nout_; o++ ) s.out[o] = out_[o];
}
//==============================================================================
bool MatrixModel::beginPresetSwitch( void )
{
  if( presetSwitching_ )
    return false;
  presetSwitching_ = true;
  return true;
}

MatrixEditResult MatrixModel::apply( JsonObject patch, uint32_t nowMs, bool numberNames )
{
  if( patch.containsKey( "preset" ) )
  {
    if( !patch["preset"].is<int>() || patch["preset"].as<int>() != preset_ )
      return { MATRIX_EDIT_CONFLICT, "preset changed; refresh the matrix" };
    patch.remove( "preset" );
  }
  if( presetSwitching_ )
    return { MATRIX_EDIT_CONFLICT, "preset switch in progress" };
  std::string reason = applyPatch( patch, nowMs, numberNames );
  return { reason.empty() ? MATRIX_EDIT_OK : MATRIX_EDIT_BAD_REQUEST, reason };
}

//==============================================================================
bool MatrixModel::aspectOffered( MatrixChannelKind side, int aspect ) const
{
  return side == MATRIX_BUS ? kLinkAspects[aspect].onBus : kLinkAspects[aspect].onOut;
}

/*! A cell of the Links grid: the aspect is offered on the side and the Channel has the block
 *  (a filter-only Input channel has only Filters). */
bool MatrixModel::cellExists( MatrixChannelKind side, int aspect, int ch ) const
{
  return aspectOffered( side, aspect ) && ch >= 0 && ch < channelCount( side )
      && ( aspect == MATRIX_ASPECT_FILTERS || !filterOnly( side, ch ) );
}

int MatrixModel::holder( const LinkList& links, int aspect, int ch )
{
  for( size_t i = 0; i < links.size(); i++ )
    for( int m : links[i].members[aspect] )
      if( m == ch )
        return (int)i;
  return -1;
}

void MatrixModel::copyAspect( int aspect, const Channel& from, Channel& to )
{
  switch( aspect )
  {
    case MATRIX_ASPECT_MUTE:     to.mute = from.mute; break;
    case MATRIX_ASPECT_FILTERS:  to.slots = from.slots; break;
    case MATRIX_ASPECT_GAIN:     to.gain = from.gain; to.gainBypass = from.gainBypass; break;
    case MATRIX_ASPECT_DELAY:    to.delay = from.delay; to.delayBypass = from.delayBypass; break;
    case MATRIX_ASPECT_POLARITY: to.polarity = from.polarity; break;
  }
}

std::string MatrixModel::applyLink( JsonObject patch, uint32_t nowMs )
{
  for( JsonPair kv : patch )
    if( strcmp( kv.key().c_str(), "link" ) != 0 )
      return std::string( "unknown field " ) + kv.key().c_str();
  JsonObject l = patch["link"];
  if( l.isNull() )
    return "link must be an object";
  static const char* const kFields[] = { "side", "op", "i", "name", "aspect", "ch", "on" };
  for( JsonPair kv : l )
  {
    bool known = false;
    for( const char* f : kFields )
      known = known || strcmp( kv.key().c_str(), f ) == 0;
    if( !known )
      return std::string( "unknown field " ) + kv.key().c_str();
  }
  MatrixChannelKind side;
  if( !parseChannelKind( l["side"].as<const char*>(), side ) )
    return "side must be bus or out";
  LinkList next = links_[side];
  const char* op = l["op"].as<const char*>();
  const bool add = op && strcmp( op, "add" ) == 0;
  if( l.containsKey( "op" ) && !add && !( op && strcmp( op, "del" ) == 0 ) )
    return "op must be add or del";
  if( add )
  {
    if( l.size() != 2 )
      return "add takes only side and op";
    if( next.size() >= maxLinks( side ) )
    {
      char buf[40];
      snprintf( buf, sizeof( buf ), "%ss have at most %d Links", sideNoun( side ), (int)maxLinks( side ) );
      return buf;
    }
    Link fresh;
    for( char c = 'A'; c < 'A' + (int)maxLinks( side ) && fresh.name.empty(); c++ )
    {
      const std::string name = std::string( sideNoun( side ) ) + " " + c;
      bool taken = false;
      for( const Link& x : next )
        taken = taken || x.name == name;
      if( !taken )
        fresh.name = name;
    }
    saveUndo();
    links_[side].push_back( fresh );
    dirty_ = true;
    lastChange_ = nowMs;
    return "";
  }

  if( !l["i"].is<int>() || l["i"].as<int>() < 0 || l["i"].as<int>() >= (int)next.size() )
    return "no such Link";
  const int i = l["i"].as<int>();
  if( op )  // del
  {
    if( l.size() != 3 )
      return "del takes only side, i and op";
    saveUndo();
    links_[side].erase( links_[side].begin() + i );
    dirty_ = true;
    lastChange_ = nowMs;
    return "";
  }
  if( l.containsKey( "name" ) )
  {
    if( l.size() != 3 )
      return "a rename takes only side, i and name";
    const char* s = l["name"].as<const char*>();
    if( !s )
      return "name must be a string";
    if( !*s )
      return "a Link needs a name";
    if( strlen( s ) > MATRIX_NAME_LEN )
      return "name too long";
    if( links_[side][i].name == s )  // unchanged: nothing to save or take back
      return "";
    saveUndo();
    links_[side][i].name = s;
    dirty_ = true;
    lastChange_ = nowMs;
    return "";
  }
  if( !l.containsKey( "aspect" ) )
    return "missing op, name or aspect";
  const int aspect = aspectFromKey( l["aspect"].as<const char*>() );
  if( aspect < 0 )
    return "no such aspect";
  if( !aspectOffered( side, aspect ) )
    return std::string( sideNoun( side ) ) + " channels have no " + kLinkAspects[aspect].key + " link";
  if( !l["ch"].is<int>() || l["ch"].as<int>() < 0 || l["ch"].as<int>() >= channelCount( side ) )
    return "no such channel";
  const int ch = l["ch"].as<int>();
  if( !l["on"].is<bool>() )
    return "on must be true or false";
  Channel* list = channels( side );
  if( !cellExists( side, aspect, ch ) )
    return list[ch].name + " has no " + kLinkAspects[aspect].key;
  std::vector<int>& column = next[i].members[aspect];
  const int h = holder( next, aspect, ch );
  if( l["on"].as<bool>() )
  {
    if( h == i )  // already ticked in this Link: nothing to save or take back
      return "";
    if( h >= 0 )
      return list[ch].name + " is in " + next[h].name + " for " + kLinkAspects[aspect].key;
    column.push_back( ch );
  }
  else
  {
    for( size_t k = 0; k < column.size(); k++ )
      if( column[k] == ch )
      {
        column.erase( column.begin() + k );
        break;
      }
  }
  Snapshot before;
  snapshot( before );
  saveUndo();
  const bool joined = l["on"].as<bool>() && column.size() > 1;
  links_[side] = next;
  if( joined )  // the new member takes over the reference's values
  {
    copyAspect( aspect, list[column[0]], list[ch] );
    writeChanges( before );
  }
  dirty_ = true;
  lastChange_ = nowMs;
  return "";
}

/*! A side's Links of a Preset file: [{"name", aspect: [Channel, ...] in tick order}, ...]. */
std::string MatrixModel::readLinks( JsonArray arr, MatrixChannelKind side, LinkList& out ) const
{
  out.clear();
  if( arr.size() > maxLinks( side ) )
    return "too many links";
  for( JsonVariant v : arr )
  {
    JsonObject o = v.as<JsonObject>();
    if( o.isNull() )
      return "bad links";
    Link l;
    const char* name = o["name"].as<const char*>();
    if( !name || !*name || strlen( name ) > MATRIX_NAME_LEN )
      return "bad link name";
    l.name = name;
    for( JsonPair kv : o )
    {
      if( strcmp( kv.key().c_str(), "name" ) == 0 )
        continue;
      const int a = aspectFromKey( kv.key().c_str() );
      if( a < 0 || !aspectOffered( side, a ) || !kv.value().is<JsonArray>() )
        return "bad links";
      for( JsonVariant m : kv.value().as<JsonArray>() )
      {
        if( !m.is<int>() || !cellExists( side, a, m.as<int>() ) )
          return "bad links";
        if( holder( out, a, m.as<int>() ) >= 0 )
          return "bad links: a Channel in two Links for one aspect";
        for( int x : l.members[a] )
          if( x == m.as<int>() )
            return "bad links";
        l.members[a].push_back( m.as<int>() );
      }
    }
    out.push_back( l );
  }
  return "";
}

/*! A side's Links for the page: the offered aspects and per Link one cell per Channel and aspect. */
void MatrixModel::putLinks( JsonObject o, MatrixChannelKind side, std::vector<std::string>& held ) const
{
  o["max"] = (int)maxLinks( side );
  JsonArray aspects = o.createNestedArray( "aspects" );
  for( int a = 0; a < MATRIX_ASPECT_COUNT; a++ )
    if( aspectOffered( side, a ) )
      aspects.add( kLinkAspects[a].key );
  const LinkList& links = links_[side];
  const int count = channelCount( side );
  held.clear();
  for( const Link& l : links )
    held.push_back( "held by " + l.name );
  JsonArray arr = o.createNestedArray( "links" );
  for( size_t i = 0; i < links.size(); i++ )
  {
    JsonObject l = arr.createNestedObject();
    l["name"] = links[i].name.c_str();
    JsonObject cells = l.createNestedObject( "cells" );
    for( int a = 0; a < MATRIX_ASPECT_COUNT; a++ )
    {
      if( !aspectOffered( side, a ) )
        continue;
      JsonArray col = cells.createNestedArray( kLinkAspects[a].key );
      for( int ch = 0; ch < count; ch++ )
      {
        const int h = holder( links, a, ch );
        if( !cellExists( side, a, ch ) )
          col.add( "n/a" );
        else if( h < 0 || h == (int)i )
          col.add( h == (int)i );
        else
          col.add( held[h].c_str() );  // const char*: not copied into the document
      }
    }
  }
}

std::string MatrixModel::applyPresetName( JsonObject patch, uint32_t nowMs )
{
  for( JsonPair kv : patch )
  {
    const char* key = kv.key().c_str();
    if( strcmp( key, "ch" ) != 0 && strcmp( key, "name" ) != 0 )
      return std::string( "unknown field " ) + key;
  }
  if( !patch.containsKey( "name" ) )
    return "missing name";
  const char* s = patch["name"].as<const char*>();
  if( !s )
    return "name must be a string";
  if( strlen( s ) > MATRIX_NAME_LEN )
    return "name too long";
  saveUndo();
  if( name_ != s )
  {
    name_ = s;
    dirty_ = true;
    lastChange_ = nowMs;
  }
  return "";
}

std::string MatrixModel::applyPatch( JsonObject patch, uint32_t nowMs, bool numberNames )
{
  if( patch.containsKey( "link" ) && !patch.containsKey( "ch" ) )  // a Channel patch never has one
    return applyLink( patch, nowMs );
  const char* kind = patch["ch"].as<const char*>();
  if( !kind )
    return "missing ch";
  if( strcmp( kind, "spdif" ) == 0 )
  {
    if( !patch["sel"].is<long>() || !spdifPairValid( patch["sel"].as<long>(), nout_ ) )
      return "no such SPDIF out";
    const uint32_t sel = (uint32_t)patch["sel"].as<long>();
    saveUndo();
    if( sel != spdif_ )
    {
      spdif_ = sel;
      port_.writeSpdifOut( spdif_, spdif_ + 1 );
      dirty_ = true;
      lastChange_ = nowMs;
    }
    return "";
  }
  if( strcmp( kind, "preset" ) == 0 )
    return applyPresetName( patch, nowMs );
  if( strcmp( kind, "addon" ) == 0 )
  {
    MatrixAddOn cfg;
    const char* err = readAddOn( patch["i2c"], cfg );
    if( err )
      return err;
    saveUndo();
    if( cfg != addOn_ )
    {
      addOn_ = cfg;
      port_.writeAddOn( addOn_ );
      dirty_ = true;
      lastChange_ = nowMs;
    }
    return "";
  }
  MatrixChannelKind chKind;
  if( !parseChannelKind( kind, chKind ) )
    return "unknown channel kind";
  const bool isBus = ( chKind == MATRIX_BUS );
  if( !patch["idx"].is<int>() )
    return "missing idx";
  const int idx = patch["idx"].as<int>();
  if( idx < 0 || idx >= channelCount( chKind ) )
    return "no such channel";

  Channel* list = channels( chKind );
  Channel next = list[idx];
  const Channel prev = next;
  const char* lacking = filterOnly( chKind, idx ) ? gainBlockKey( patch ) : NULL;
  if( lacking )
  {
    char label[32], buf[64];  // label: "Input %d.%d" fits 29 chars
    busLabel( idx, label, sizeof( label ) );
    snprintf( buf, sizeof( buf ), "%s has no %s", label, lacking );
    return buf;
  }
  bool slotChanged = false;
  bool muteChanged = false, gainChanged = false, delayChanged = false, polarityChanged = false;

  for( JsonPair kv : patch )
  {
    const char* key = kv.key().c_str();
    JsonVariant v = kv.value();
    if( strcmp( key, "ch" ) == 0 || strcmp( key, "idx" ) == 0 )
      continue;
    if( strcmp( key, "name" ) == 0 )
    {
      const char* s = v.as<const char*>();
      if( !s )
        return "name must be a string";
      if( strlen( s ) > MATRIX_NAME_LEN )
        return "name too long";
      if( !numberNames && prev.name != s )  // unchanged: a stored duplicate stays until it is renamed
      {
        const std::string clash = nameClash( chKind, list, idx, s );
        if( !clash.empty() )
          return clash;
      }
      next.name = s;
    }
    else if( strcmp( key, "mute" ) == 0 )
    {
      if( !v.is<bool>() )
        return "mute must be true or false";
      next.mute = v.as<bool>();
      muteChanged = true;
    }
    else if( strcmp( key, "gain" ) == 0 )
    {
      if( !v.is<float>() )
        return "gain must be a number";
      const float g = v.as<float>();
      if( !( g >= kGainMin && g <= kGainMax ) )
        return "gain out of range";
      next.gain = g;
      gainChanged = true;
    }
    else if( strcmp( key, "gainBypass" ) == 0 )
    {
      if( !v.is<bool>() )
        return "gainBypass must be true or false";
      next.gainBypass = v.as<bool>();
      gainChanged = true;
    }
    else if( strcmp( key, "polarity" ) == 0 || strcmp( key, "delayUs" ) == 0 || strcmp( key, "delayBypass" ) == 0 )
    {
      if( isBus )
        return std::string( "Input channels have no " ) + key;
      if( strcmp( key, "polarity" ) == 0 )
      {
        if( !v.is<bool>() )
          return "polarity must be true or false";
        next.polarity = v.as<bool>();
        polarityChanged = true;
      }
      else if( strcmp( key, "delayBypass" ) == 0 )
      {
        if( !v.is<bool>() )
          return "delayBypass must be true or false";
        next.delayBypass = v.as<bool>();
        delayChanged = true;
      }
      else
      {
        if( !v.is<float>() )
          return "delayUs must be a number";
        const double us = v.as<double>();
        if( !( us >= 0.0 && us <= 1e6 ) )
          return "delay out of range";
        const int samples = (int)floor( us * kSampleRate / 1e6 + 0.5 );
        if( samples > maxDelay_ )
          return "delay out of range";
        next.delay = samples;
        delayChanged = true;
      }
    }
    else if( strcmp( key, "slot" ) == 0 )
    {
      if( !v.is<JsonObject>() )
        return "slot must be an object";
      std::string err = applySlot( v.as<JsonObject>(), next );
      if( !err.empty() )
        return err;
      slotChanged = true;
    }
    else if( strcmp( key, "slots" ) == 0 )  // the whole list, e.g. from a Filter file
    {
      if( !v.is<JsonArray>() )
        return "slots must be an array";
      next.slots.clear();
      for( JsonVariant s : v.as<JsonArray>() )
      {
        if( !s.is<JsonObject>() )
          return "slots must hold objects";
        std::string err = editSlot( s.as<JsonObject>(), next, -1 );
        if( !err.empty() )
          return err;
      }
      slotChanged = true;
    }
    else if( strcmp( key, "source" ) == 0 && isBus )
    {
      if( !v.is<long>() || !sourceValid( v.as<long>() ) )
        return "no such source";
      next.sel = (int)v.as<long>();
    }
    else if( strcmp( key, "route" ) == 0 && !isBus )
    {
      if( !v.is<int>() || v.as<int>() < 0 || v.as<int>() >= numRoutes() )
        return "no such route";
      next.sel = v.as<int>();
    }
    else
      return std::string( "unknown field " ) + key;
  }

  Snapshot before;
  snapshot( before );
  saveUndo();
  list[idx] = next;
  if( numberNames && patch.containsKey( "name" ) )
  {
    list[idx].name = prev.name;
    importName( chKind, idx, next.name );
    dirty_ = true;  // it may have renamed other Channels too
    lastChange_ = nowMs;
  }

  // Linked editing: each changed aspect goes to the other members of the column holding it.
  const bool changed[MATRIX_ASPECT_COUNT] = { muteChanged, slotChanged, gainChanged, delayChanged, polarityChanged };
  for( int a = 0; a < MATRIX_ASPECT_COUNT; a++ )
  {
    const int h = changed[a] ? holder( links_[chKind], a, idx ) : -1;
    if( h < 0 )
      continue;
    for( int member : links_[chKind][h].members[a] )
      if( member != idx )
        copyAspect( a, next, list[member] );
  }
  writeChanges( before );

  const bool switched = next.sel != prev.sel;
  if( slotChanged || next.name != prev.name || next.mute != prev.mute || next.gain != prev.gain || switched
      || next.gainBypass != prev.gainBypass || next.polarity != prev.polarity || next.delay != prev.delay
      || next.delayBypass != prev.delayBypass )
  {
    dirty_ = true;
    lastChange_ = nowMs;
  }
  return "";
}

void MatrixModel::undo( void )
{
  if( !undo_.valid )
    return;
  spdif_ = undo_.spdif;
  addOn_ = undo_.addOn;
  name_ = undo_.name;
  links_[MATRIX_BUS] = undo_.links[MATRIX_BUS];
  links_[MATRIX_OUT] = undo_.links[MATRIX_OUT];
  for( int b = 0; b < nbus_; b++ ) bus_[b] = undo_.bus[b];
  for( int o = 0; o < nout_; o++ ) out_[o] = undo_.out[o];
  dirty_ = undo_.dirty;
  lastChange_ = undo_.lastChange;
  undo_.valid = false;
}

//==============================================================================
void MatrixModel::applyAll( void )
{
  for( int b = 0; b < nbus_; b++ )
  {
    if( !filterOnly( b ) )
    {
      port_.writeSource( b, (uint32_t)bus_[b].sel );
      port_.writeGain( MATRIX_BUS, b, linear( bus_[b] ) );
    }
    writeStages( MATRIX_BUS, b, bus_[b], NULL );
  }
  for( int o = 0; o < nout_; o++ )
  {
    port_.writeRoute( o, out_[o].sel );
    port_.writeGain( MATRIX_OUT, o, linear( out_[o] ) );
    port_.writePolarity( o, out_[o].polarity );
    port_.writeDelay( o, out_[o].delayBypass ? 0 : out_[o].delay );
    writeStages( MATRIX_OUT, o, out_[o], NULL );
  }
  port_.writeSpdifOut( spdif_, spdif_ + 1 );
}

std::string MatrixModel::coeffsJson( const char* ch, int idx ) const
{
  MatrixChannelKind kind;
  if( !parseChannelKind( ch, kind ) )
    return "";
  if( idx < 0 || idx >= channelCount( kind ) )
    return "";
  const Channel& c = channels( kind )[idx];
  std::vector<Coef> st;
  stages( c, st );
  DynamicJsonDocument doc( 512 + 160 * nbiquad_ );
  doc["fs"] = (int)kSampleRate;
  JsonArray bq = doc.createNestedArray( "bq" );
  int at = 0;
  for( size_t i = 0; i < c.slots.size(); i++ )
  {
    const int n = cost( c.slots[i] );
    for( int s = at; s < at + n && !c.slots[i].bypass; s++ )
    {
      // the DSP stores 8.24, convertTo824() truncates: floor to its grid; order b0 b1 b2 a1 a2
      const double v[5] = { st[s].b[0], st[s].b[1], st[s].b[2], st[s].a[1], st[s].a[2] };
      JsonArray row = bq.createNestedArray();
      for( int k = 0; k < 5; k++ )
        row.add( floor( v[k] * 16777216.0 ) / 16777216.0 );
    }
    at += n;
  }
  return toString( doc );
}

bool MatrixModel::filterRow( const char* ch, int idx, FilterFileRow& row ) const
{
  static_assert( (int)FILTERFILE_PEQ == SLOT_PEQ && (int)FILTERFILE_HP == SLOT_HP && (int)FILTERFILE_LP == SLOT_LP
                 && (int)FILTERFILE_LSHELF == SLOT_LSHELF && (int)FILTERFILE_HSHELF == SLOT_HSHELF
                 && (int)FILTERFILE_PHASE == SLOT_PHASE, "FilterFileType follows SlotType" );
  MatrixChannelKind kind;
  if( !parseChannelKind( ch, kind ) )
    return false;
  const bool isBus = ( kind == MATRIX_BUS );
  if( idx < 0 || idx >= channelCount( kind ) )
    return false;
  const Channel& c = channels( kind )[idx];
  row.hasName = true;
  row.name = c.name;
  row.gain = c.gain;
  row.delay = isBus ? 0 : c.delay;
  row.inverted = !isBus && c.polarity;
  row.blocks.clear();
  for( size_t i = 0; i < c.slots.size(); i++ )
  {
    const Slot& sl = c.slots[i];
    FilterFileBlock b = { 0, (FilterFileType)sl.type, sl.lr, sl.order, sl.freq, 0.0, 0.0, 0.0, sl.bypass };
    if( sl.type == SLOT_PEQ || sl.type == SLOT_LSHELF || sl.type == SLOT_HSHELF )
      b.gain = sl.gain;
    if( sl.type == SLOT_PEQ || sl.type == SLOT_PHASE )
      b.q = sl.q;
    if( sl.type == SLOT_LSHELF || sl.type == SLOT_HSHELF )
      b.s = sl.slope;
    row.blocks.push_back( b );
  }
  return true;
}

//==============================================================================
void MatrixModel::putChannel( JsonObject o, const Channel& c, const char* selKey, bool withLimits, int after ) const
{
  o["name"] = c.name.c_str();
  if( after >= 0 )  // filter-only Input channel: no Source, mute or gain
  {
    if( withLimits )
      o["after"] = after;
  }
  else
  {
    o[selKey] = c.sel;
    o["mute"] = c.mute;
    o["gain"] = c.gain;
    o["gainBypass"] = c.gainBypass;
  }
  if( strcmp( selKey, "route" ) == 0 )  // Outputs only
  {
    o["polarity"] = c.polarity;
    o["delaySamples"] = c.delay;
    o["delayBypass"] = c.delayBypass;
    if( withLimits )
    {
      o["delayUs"] = c.delay * 1e6 / kSampleRate;
      o["delayMm"] = c.delay * 343000.0 / kSampleRate;
    }
  }
  JsonArray slots = o.createNestedArray( "slots" );
  for( size_t i = 0; i < c.slots.size(); i++ )
  {
    JsonObject s = slots.createNestedObject();
    const Slot& sl = c.slots[i];
    s["type"] = kTypeNames[sl.type];
    if( sl.type == SLOT_HP || sl.type == SLOT_LP )
    {
      s["design"] = sl.lr ? "lr" : "bw";
      s["order"] = sl.order;
    }
    s["freq"] = sl.freq;
    s["q"] = sl.q;
    s["gain"] = sl.gain;
    s["slope"] = sl.slope;
    s["bypass"] = sl.bypass;
    if( withLimits )
      s["avail"] = nbiquad_ - used( c ) + cost( sl );  // biquads this Slot may take on a type/order change
  }
  if( withLimits )
  {
    const int free = nbiquad_ - used( c );
    o["budget"] = nbiquad_;
    o["used"] = used( c );
    o["free"] = free;
  }
}

static std::string toString( const JsonDocument& doc )
{
  std::string s( measureJson( doc ), 0 );
  serializeJson( doc, &s[0], s.size() + 1 );
  return s;
}

/*! A document that got no memory drops every value silently: out of memory instead. */
static void requireMemory( const JsonDocument& doc )
{
  if( doc.capacity() == 0 )
    throw std::bad_alloc();
}

/*! Upper bound of the document of one Channel, in the state reply or a Preset file (parsed in
 *  place): the keys putChannel() writes, with some room for unknown ones in a file. */
size_t MatrixModel::channelDocCapacity( void ) const
{
  return JSON_OBJECT_SIZE( 14 ) + JSON_ARRAY_SIZE( nbiquad_ ) + nbiquad_ * JSON_OBJECT_SIZE( 10 );
}

/*! The text of head with the Channels as its last members "buses" and "outs". Each Channel has
 *  the document to itself, and the text is measured first: no heap block is larger than the
 *  text, however many Channels are full. */
std::string MatrixModel::withChannels( const JsonDocument& head, bool withLimits ) const
{
  DynamicJsonDocument doc( channelDocCapacity() );
  requireMemory( doc );
  std::string s;
  size_t len = 0;
  for( bool write : { false, true } )
  {
    if( write )
      s = std::string( len, 0 );
    len = 0;
    const auto putJson = [&]( const JsonDocument& json )
    {
      len += write ? serializeJson( json, &s[len], s.size() - len + 1 ) : measureJson( json );
    };
    const auto putText = [&]( const char* text )
    {
      if( write )
        s.replace( len, strlen( text ), text );
      len += strlen( text );
    };
    putJson( head );
    len--;  // the Channels go before the closing brace
    for( MatrixChannelKind side : { MATRIX_BUS, MATRIX_OUT } )
    {
      const bool isBus = ( side == MATRIX_BUS );
      putText( isBus ? ",\"buses\":[" : ",\"outs\":[" );
      for( int i = 0; i < channelCount( side ); i++ )
      {
        if( i > 0 )
          putText( "," );
        putChannel( doc.to<JsonObject>(), channels( side )[i], isBus ? "source" : "route", withLimits,
                    isBus ? followed( i ) : -1 );
        putJson( doc );
      }
      putText( "]" );
    }
    putText( "}" );
  }
  return s;
}

/*! Size of stateJson()'s document, which holds everything but the Channels: one that is too
 *  small drops values silently. It holds no copied strings. */
size_t MatrixModel::stateHeadCapacity( void ) const
{
  size_t size = JSON_ARRAY_SIZE( 400 );  // everything but the Links
  for( MatrixChannelKind side : { MATRIX_BUS, MATRIX_OUT } )
    size += links_[side].size() * ( JSON_ARRAY_SIZE( 1 ) + JSON_OBJECT_SIZE( 2 ) + JSON_OBJECT_SIZE( MATRIX_ASPECT_COUNT )
                                    + MATRIX_ASPECT_COUNT * JSON_ARRAY_SIZE( channelCount( side ) ) );
  return size;
}

std::string MatrixModel::stateJson( void ) const
{
  DynamicJsonDocument doc( stateHeadCapacity() );
  requireMemory( doc );
  doc["preset"] = preset_;
  doc["presetname"] = name_.c_str();
  doc["nbus"] = nbus_;
  doc["nout"] = nout_;
  doc["nbiquad"] = nbiquad_;
  doc["gainmin"] = kGainMin;
  doc["gainmax"] = kGainMax;
  doc["delaymax"] = maxDelay_;
  JsonObject peq = doc.createNestedObject( "peq" );
  peq["fmin"] = kFreqMin;
  peq["fmax"] = kFreqMax;
  peq["qmin"] = kQMin;
  peq["qmax"] = kQMax;
  peq["gmin"] = kPeqGainMin;
  peq["gmax"] = kPeqGainMax;
  doc["slopemin"] = kSlopeMin;
  doc["slopemax"] = kSlopeMax;
  JsonArray types = doc.createNestedArray( "types" );  // Slot types in the order of the page's dropdown
  for( int n = 0; n < kNumTypes; n++ )
    types.add( kTypeNames[n] );
  JsonArray choices = doc.createNestedArray( "choices" );  // every selectable type/order and its biquad cost
  for( int n = 0; n < choiceCount(); n++ )
  {
    const Slot s = choice( n );
    JsonObject o = choices.createNestedObject();
    o["t"] = kTypeNames[s.type];
    if( s.type == SLOT_HP || s.type == SLOT_LP )
    {
      o["d"] = s.lr ? "lr" : "bw";
      o["o"] = s.order;
    }
    o["c"] = cost( s );
  }
  JsonArray srcs = doc.createNestedArray( "sources" );
  std::string names[kNumSources];
  for( int n = 0; n < kNumSources; n++ )
  {
    names[n] = sourceName( n );
    JsonObject s = srcs.createNestedObject();
    s["n"] = names[n].c_str();
    s["v"] = (long)sourceCode( n );
  }
  JsonArray routes = doc.createNestedArray( "routes" );
  std::vector<std::string> shown( nbus_ );
  for( int b = 0; b < nbus_; b++ )
  {
    shown[b] = shownName( MATRIX_BUS, b, bus_[b] );
    if( !nameClash( MATRIX_BUS, bus_, b, bus_[b].name ).empty() )  // a stored duplicate
      shown[b] += " (" + label( MATRIX_BUS, b ) + ")";
  }
  std::vector<std::string> routeNames( numRoutes() );
  for( int r = 0; r < numRoutes(); r++ )
  {
    const int b = routeBus( r );
    routeNames[r] = b >= 0 ? shown[b] : shown[0] + " + " + shown[1];
    routes.add( routeNames[r].c_str() );
  }
  JsonObject links = doc.createNestedObject( "links" );
  std::vector<std::string> held[MATRIX_CHANNEL_KINDS];
  for( MatrixChannelKind side : { MATRIX_BUS, MATRIX_OUT } )
    putLinks( links.createNestedObject( channelKindName( side ) ), side, held[side] );
  doc["spdifout"] = (long)spdif_;
  JsonArray spdifOpts = doc.createNestedArray( "spdifopts" );
  std::string spdifNames[kNumSpdifSrcPairs + MATRIX_MAX_OUT / 2];
  for( int n = 0; n < kNumSpdifSrcPairs + nout_ / 2; n++ )
  {
    spdifNames[n] = spdifPairName( n );
    JsonObject s = spdifOpts.createNestedObject();
    s["n"] = spdifNames[n].c_str();
    s["v"] = (long)spdifPairCode( n );
  }
  return withChannels( doc, true );
}

/*! Upper bound of the document of a valid Preset file of this Plugin without its Channels: the
 *  keys savePreset() writes, with some room for unknown ones in a file. */
size_t MatrixModel::presetHeadCapacity( void ) const
{
  const size_t link = JSON_OBJECT_SIZE( 1 + MATRIX_ASPECT_COUNT ) + MATRIX_ASPECT_COUNT * JSON_ARRAY_SIZE( MATRIX_MAX_OUT );
  return JSON_OBJECT_SIZE( 8 ) + JSON_ARRAY_SIZE( 3 ) + JSON_OBJECT_SIZE( 2 ) + JSON_ARRAY_SIZE( MATRIX_MAX_BUS_LINKS )
       + JSON_ARRAY_SIZE( MATRIX_MAX_OUT_LINKS ) + ( MATRIX_MAX_BUS_LINKS + MATRIX_MAX_OUT_LINKS ) * link;
}

std::string MatrixModel::savePreset( void ) const
{
  DynamicJsonDocument doc( presetHeadCapacity() );
  requireMemory( doc );
  doc["v"] = kPresetVersion;
  if( !name_.empty() )
    doc["name"] = name_.c_str();
  doc["spdif"] = (long)spdif_;
  if( addOn_.set )
  {
    JsonArray addon = doc.createNestedArray( "addon" );
    addon.add( addOn_.addr );
    addon.add( addOn_.reg );
    addon.add( addOn_.data );
  }
  JsonObject links = doc.createNestedObject( "links" );
  for( MatrixChannelKind side : { MATRIX_BUS, MATRIX_OUT } )
  {
    JsonArray arr = links.createNestedArray( channelKindName( side ) );
    for( const Link& l : links_[side] )
    {
      JsonObject o = arr.createNestedObject();
      o["name"] = l.name.c_str();
      for( int a = 0; a < MATRIX_ASPECT_COUNT; a++ )
      {
        if( !aspectOffered( side, a ) )
          continue;
        JsonArray m = o.createNestedArray( kLinkAspects[a].key );
        for( int ch : l.members[a] )
          m.add( ch );
      }
    }
  }
  return withChannels( doc, false );
}

std::string MatrixModel::readChannel( JsonObject o, MatrixChannelKind kind, int idx, Channel& c ) const
{
  const bool isBus = ( kind == MATRIX_BUS );
  const bool inputFilterOnly = filterOnly( kind, idx );
  const char* n = o["name"].as<const char*>();
  if( !n || strlen( n ) > MATRIX_NAME_LEN )
    return "bad name";
  if( inputFilterOnly )  // filter-only Input channel: name and Slots only
  {
    if( gainBlockKey( o ) )
    {
      char label[32], buf[64];  // label: "Input %d.%d" fits 29 chars
      busLabel( idx, label, sizeof( label ) );
      snprintf( buf, sizeof( buf ), "%s has no gain, mute or Source", label );
      return buf;
    }
    c.sel = 0;
  }
  else if( !o["mute"].is<bool>() )
    return "bad mute";
  else if( !o["gain"].is<float>() || !( o["gain"].as<float>() >= kGainMin && o["gain"].as<float>() <= kGainMax ) )
    return "bad gain";
  else if( isBus )
  {
    if( !o["source"].is<long>() || !sourceValid( o["source"].as<long>() ) )
      return "bad source";
    c.sel = (int)o["source"].as<long>();
  }
  else
  {
    if( !o["route"].is<int>() || o["route"].as<int>() < 0 || o["route"].as<int>() >= numRoutes() )
      return "bad route";
    c.sel = o["route"].as<int>();
  }
  // optional: presets from before polarity, delay and bypass have none
  c.gainBypass = o["gainBypass"] | false;
  c.polarity = false;
  c.delay = 0;
  c.delayBypass = false;
  if( !isBus )
  {
    c.polarity = o["polarity"] | false;
    c.delay = o["delaySamples"] | 0;
    c.delayBypass = o["delayBypass"] | false;
    if( c.delay < 0 || c.delay > maxDelay_ )
      return "bad delay";
  }
  c.slots.clear();
  JsonArray slots = o["slots"];  // optional: presets from before the Filter row have none
  for( JsonObject s : slots )
  {
    Slot sl = choice( 0 );
    if( !s["freq"].is<float>() || !s["q"].is<float>() || !s["gain"].is<float>() || !s["bypass"].is<bool>() )
      return "bad slot";
    sl.freq = s["freq"];
    sl.q = s["q"];
    sl.gain = s["gain"];
    sl.bypass = s["bypass"];
    // optional: presets from before the Slot types are all PEQs
    if( s.containsKey( "type" ) )
    {
      const int k = typeFromName( s["type"].as<const char*>() );
      if( k < 0 )
        return "bad slot";
      sl.type = (SlotType)k;
    }
    // optional, but not coerced when present
    sl.lr = false;
    if( s.containsKey( "design" ) )
    {
      const char* d = s["design"].as<const char*>();
      if( !d || ( strcmp( d, "bw" ) != 0 && strcmp( d, "lr" ) != 0 ) )
        return "bad slot";
      sl.lr = ( strcmp( d, "lr" ) == 0 );
    }
    sl.order = 2;
    if( s.containsKey( "order" ) )
    {
      if( !s["order"].is<int>() )
        return "bad slot";
      sl.order = s["order"].as<int>();
    }
    sl.slope = 1.0f;
    if( s.containsKey( "slope" ) )
    {
      if( !s["slope"].is<float>() )
        return "bad slot";
      sl.slope = s["slope"].as<float>();
    }
    if( normalizeSlot( sl ) )
      return "bad slot";
    c.slots.push_back( sl );
  }
  if( used( c ) > nbiquad_ )
    return "too many slots";
  c.name = n;
  c.mute = !inputFilterOnly && o["mute"].as<bool>();
  c.gain = inputFilterOnly ? 0.0f : o["gain"].as<float>();
  return "";
}

std::string MatrixModel::loadPreset( const std::string& json, MatrixRampSet* ramp )
{
  return load( json, ramp, false );
}

std::string MatrixModel::switchPreset( const std::string& json, const MatrixAddOn* addOn, bool dip )
{
  return load( json, NULL, true, addOn, dip );
}

void MatrixModel::switchPreset( const ParsedPreset& file, const MatrixAddOn* addOn, bool dip )
{
  applyParsed( file, NULL, true, addOn, dip );
}

MatrixEditResult MatrixModel::importPreset( const std::string& json, int preset, uint32_t nowMs )
{
  std::vector<char> buf( json.begin(), json.end() );
  buf.push_back( '\0' );
  ParsedPreset file;
  const std::string reason = parsePreset( buf.data(), file );
  if( !reason.empty() )
    return { MATRIX_EDIT_BAD_REQUEST, reason };
  return importPreset( file, preset, nowMs );
}

MatrixEditResult MatrixModel::importPreset( const ParsedPreset& file, int preset, uint32_t nowMs )
{
  if( preset != preset_ )
    return { MATRIX_EDIT_CONFLICT, "preset changed; refresh the matrix" };
  if( presetSwitching_ )
    return { MATRIX_EDIT_CONFLICT, "preset switch in progress" };
  saveUndo();
  applyParsed( file, NULL, true, &file.addOn );
  for( MatrixChannelKind side : { MATRIX_BUS, MATRIX_OUT } )
    numberDuplicates( side, -1 );
  undo_.valid = true;  // applyParsed() dropped it; the snapshot from before the import still holds
  dirty_ = true;
  lastChange_ = nowMs;
  return { MATRIX_EDIT_OK, "" };
}

MatrixEditResult MatrixModel::clearPreset( int preset, uint32_t nowMs )
{
  if( preset != preset_ )
    return { MATRIX_EDIT_CONFLICT, "preset changed; refresh the matrix" };
  if( presetSwitching_ )
    return { MATRIX_EDIT_CONFLICT, "preset switch in progress" };
  saveUndo();
  resetTo( NULL, true );
  undo_.valid = true;  // resetTo() dropped it; the snapshot from before the Clear still holds
  dirty_ = true;
  lastChange_ = nowMs;
  return { MATRIX_EDIT_OK, "" };
}

std::string MatrixModel::load( const std::string& json, MatrixRampSet* ramp, bool shared, const MatrixAddOn* addOn,
                               bool dip )
{
  std::vector<char> buf( json.begin(), json.end() );
  buf.push_back( '\0' );
  ParsedPreset p;
  const std::string err = parsePreset( buf.data(), p );
  if( !err.empty() )
    return err;
  applyParsed( p, ramp, shared, addOn, dip );
  return "";
}

static const char* const kPresetTooLarge = "preset is too large";
static const char* const kPresetNotJson = "preset is not valid JSON";

/*! Parses the Channel list of a side (scan stands behind its bracket) into out, each Channel in
 *  place in doc, and blanks the list. list receives the number of Channels and why the first bad
 *  one is refused. Returns "", or the reason if the list is too large or not valid JSON. */
std::string MatrixModel::parseChannels( JsonScan& scan, MatrixChannelKind side, JsonDocument& doc,
                                        ParsedPreset& out, ChannelListResult& list ) const
{
  // a Channel sits two levels down in the file
  const DeserializationOption::NestingLimit nesting( ARDUINOJSON_DEFAULT_NESTING_LIMIT - 2 );
  char* const begin = scan.pos();
  if( !scan.space() )
    return kPresetNotJson;
  while( *scan.pos() != ']' || list.count > 0 )
  {
    char* const text = scan.pos();
    if( !scan.value() )
      return kPresetNotJson;
    const DeserializationError err = deserializeJson( doc, text, scan.pos() - text, nesting );
    if( err )
      return err == DeserializationError::NoMemory ? kPresetTooLarge : kPresetNotJson;
    const int idx = list.count++;
    if( idx < channelCount( side ) && list.reason.empty() )
      list.reason = readChannel( doc.as<JsonObject>(), side, idx, ( side == MATRIX_BUS ? out.bus : out.out )[idx] );
    if( !scan.space() )
      return kPresetNotJson;
    if( *scan.pos() == ']' )
      break;
    if( !scan.take( ',' ) || !scan.space() )
      return kPresetNotJson;
  }
  memset( begin, ' ', scan.pos() - begin );
  scan.take( ']' );
  return "";
}

/*! Parses the Channel lists of a Preset file and blanks them, so that the rest fits a small
 *  document. lists is by MatrixChannelKind; of a repeated list the last one counts. Returns like
 *  parseChannels(); what is wrong outside the lists may be left to the parser of the rest. */
std::string MatrixModel::splitPreset( char* json, ParsedPreset& out, ChannelListResult lists[] ) const
{
  // In place, a member of a Preset file takes one pool slot per at least 6 characters
  // ("q":1,); one per 4 leaves room, and a small file needs no document of a full Channel.
  const size_t bySize = ( strlen( json ) / 4 + 64 ) * JSON_ARRAY_SIZE( 1 );
  DynamicJsonDocument doc( bySize < channelDocCapacity() ? bySize : channelDocCapacity() );
  requireMemory( doc );
  JsonScan scan( json );
  if( !scan.space() || !scan.take( '{' ) )
    return "";  // no object
  do
  {
    if( !scan.space() )
      return kPresetNotJson;
    if( *scan.pos() == '}' )  // an empty object; behind a comma the parser of the rest refuses it
      return "";
    char* const key = scan.pos();
    if( !scan.value() )
      return kPresetNotJson;
    ChannelListResult* list = NULL;
    MatrixChannelKind side = MATRIX_BUS;
    for( MatrixChannelKind kind : { MATRIX_BUS, MATRIX_OUT } )
      if( JsonScan::keyIs( key, scan.pos(), kind == MATRIX_BUS ? "buses" : "outs" ) )
      {
        side = kind;
        list = &lists[kind];
      }
    if( !scan.space() || !scan.take( ':' ) || !scan.space() )
      return kPresetNotJson;
    if( list && *scan.pos() != 'n' )  // ArduinoJson: a null leaves the value of a repeated key as it was
      *list = ChannelListResult();
    if( list && scan.take( '[' ) )
    {
      const std::string reason = parseChannels( scan, side, doc, out, *list );
      if( !reason.empty() )
        return reason;
    }
    else if( !scan.value() )
      return kPresetNotJson;
    if( !scan.space() )
      return kPresetNotJson;
  } while( scan.take( ',' ) );
  return "";
}

std::string MatrixModel::parsePreset( char* json, ParsedPreset& out ) const
{
  if( !json || !*json )
    return "empty preset file";
  ChannelListResult lists[MATRIX_CHANNEL_KINDS];
  const std::string split = splitPreset( json, out, lists );
  if( !split.empty() )
    return split;
  DynamicJsonDocument doc( presetHeadCapacity() );  // the rest of the file
  requireMemory( doc );
  const DeserializationError jerr = deserializeJson( doc, json );
  if( jerr )
    return jerr == DeserializationError::NoMemory ? kPresetTooLarge : kPresetNotJson;
  const int version = doc["v"] | 0;
  if( version != kPresetVersion )  // no migration: an older Preset falls back to the Baseline
    return version >= 1 && version < kPresetVersion ? "preset version too old" : "unknown preset version";
  if( lists[MATRIX_BUS].count != nbus_ || lists[MATRIX_OUT].count != nout_ )
    return "preset has the wrong channel count";

  out.name.clear();  // optional: unnamed Presets and those from before Preset names have none
  if( doc.containsKey( "name" ) )
  {
    const char* name = doc["name"].as<const char*>();
    if( !name || strlen( name ) > MATRIX_NAME_LEN )
      return "bad preset name";
    out.name = name;
  }

  out.spdif = spdifPairCode( 0 );  // optional: presets from before the SPDIF out selector have none
  if( doc.containsKey( "spdif" ) )
  {
    if( !doc["spdif"].is<long>() || !spdifPairValid( doc["spdif"].as<long>(), nout_ ) )
      return "bad spdif";
    out.spdif = (uint32_t)doc["spdif"].as<long>();
  }

  out.addOn = MatrixAddOn();  // optional: only with Add-on B, and not in presets from before it
  if( doc.containsKey( "addon" ) && readAddOn( doc["addon"], out.addOn ) )
    return "bad addon";

  JsonObject links = doc["links"];
  if( doc.containsKey( "links" ) && links.isNull() )
    return "bad links";
  for( MatrixChannelKind side : { MATRIX_BUS, MATRIX_OUT } )
  {
    const char* key = channelKindName( side );
    out.links[side].clear();
    if( links.containsKey( key ) && !links[key].is<JsonArray>() )
      return "bad links";
    std::string err = readLinks( links[key].as<JsonArray>(), side, out.links[side] );
    if( !err.empty() )
      return err;
  }

  return lists[MATRIX_BUS].reason.empty() ? lists[MATRIX_OUT].reason : lists[MATRIX_BUS].reason;
}

void MatrixModel::applyParsed( const ParsedPreset& p, MatrixRampSet* ramp, bool shared, const MatrixAddOn* addOn,
                               bool dip )
{
  Snapshot before;
  snapshot( before );
  const uint32_t spdifBefore = spdif_;
  for( int b = 0; b < nbus_; b++ ) bus_[b] = p.bus[b];
  for( int o = 0; o < nout_; o++ ) out_[o] = p.out[o];
  links_[MATRIX_BUS] = p.links[MATRIX_BUS];
  links_[MATRIX_OUT] = p.links[MATRIX_OUT];
  spdif_ = p.spdif;
  name_ = p.name;
  undo_.valid = false;
  dirty_ = false;
  writeDiff( before, spdifBefore, ramp, shared, addOn, dip );
}

//==============================================================================
bool MatrixModel::saveDue( uint32_t nowMs ) const
{
  return dirty_ && (uint32_t)( nowMs - lastChange_ ) >= MATRIX_SAVE_DELAY_MS;
}

void MatrixModel::markSaved( void )
{
  dirty_ = false;
}
