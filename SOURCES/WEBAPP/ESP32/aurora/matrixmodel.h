#ifndef MATRIXMODEL_H_
#define MATRIXMODEL_H_

#include <stdint.h>
#include <string>
#include <vector>
#include <ArduinoJson.h>
#include "matrixlimits.h"

/*! State and rules of the matrix plugin: up to four Input channels (Input 1/2 each with a
 *  Source, gain and mute; Input 3/4 filter-only, after the Filter row of Input 1/2, ADR 0007),
 *  eight Output channels (each routed to Input 1, Input 2, Input 1+2, Input 3 or Input 4), per Channel name, mute and
 *  gain. No Arduino or I2C dependencies: every change to the DSP goes through the
 *  injected MatrixPort, so the model is tested on the host with a fake port.
 */

enum MatrixChannelKind { MATRIX_BUS, MATRIX_OUT, MATRIX_CHANNEL_KINDS };

/*! The Channel kind a request names: "bus" or "out" (case-sensitive). false for anything else
 *  and for NULL. */
bool parseChannelKind( const char* ch, MatrixChannelKind& kind );
/*! "bus" or "out". */
const char* channelKindName( MatrixChannelKind kind );

struct FilterFileRow;  // filterfile.h
class JsonScan;        // jsonscan.h

/*! Add-on B (SPDIF mux) I2C config of a Preset: one register write. set = false:
 *  unknown / no Add-on B, nothing is written. */
struct MatrixAddOn
{
  bool set;
  uint8_t addr;  // 8-bit I2C address as stored in /addoncfg.00N (the 7-bit one is addr >> 1)
  uint8_t reg, data;
  bool operator==( const MatrixAddOn& o ) const { return set == o.set && addr == o.addr && reg == o.reg && data == o.data; }
  bool operator!=( const MatrixAddOn& o ) const { return !( *this == o ); }
};

/*! Writes the model asks the DSP for. */
struct MatrixPort
{
  /*! Gain block of a Channel; linear 0.0 = mute. */
  virtual void writeGain( MatrixChannelKind kind, int idx, double linear ) = 0;
  /*! Route selector of an Output: 0 = Input 1, 1 = Input 2, 2 = Input 1+2, 3 = Input 3, 4 = Input 4. */
  virtual void writeRoute( int out, int route ) = 0;
  /*! Source mux of a Bus; sel = (port << 16) | channel as in the input select. */
  virtual void writeSource( int bus, uint32_t sel ) = 0;
  /*! Polarity block of an Output. */
  virtual void writePolarity( int out, bool invert ) = 0;
  /*! Delay block of an Output in whole samples (48 kHz). */
  virtual void writeDelay( int out, int samples ) = 0;
  /*! SPDIF output mux: left and right codes (port << 16) | channel as in the input select. */
  virtual void writeSpdifOut( uint32_t left, uint32_t right ) = 0;
  /*! Pauses the write sequence, e.g. until a gain ramp has finished. */
  virtual void waitMs( int ms ) = 0;
  /*! Start of a dip, before its ramp down; endHold( ms ) pauses until ms have passed since
   *  it, so ramp down, wait and difference take the same ms whatever was written. */
  virtual void startHold( void ) = 0;
  virtual void endHold( int ms ) = 0;
  /*! One biquad of a Channel (stage 0 = first). a[3], b[3] as made by the
   *  AudioFilterFactory (a[0] = 1, a1/a2 already negated for the DSP). */
  virtual void writeBiquad( MatrixChannelKind kind, int idx, int stage, const float a[3], const float b[3] ) = 0;
  /*! The Add-on B config register write. */
  virtual void writeAddOn( const MatrixAddOn& cfg ) = 0;
};

/*! Coefficients of one biquad as made by the AudioFilterFactory. */
struct MatrixCoef
{
  float a[3], b[3];
};

#define MATRIX_MAX_BUS 4
#define MATRIX_MAX_OUT 8
#define MATRIX_MAX_BUS_LINKS 4  // Input A..D: four Input channels have no room for more useful Links
#define MATRIX_MAX_OUT_LINKS 8  // Output A..H
#define MATRIX_MAX_DELAY_SAMPLES 1920  // 40 ms at 48 kHz
#define MATRIX_SAVE_DELAY_MS 2000
#define MATRIX_RAMP_MS 20  // gain slew to settle before a route/Source switch or a biquad write
#define MATRIX_DIP_MS 250  // a dip's hold: ramp down + wait + difference; must exceed the slowest full-Preset write

/*! The aspects a Link shares (GLOSSARY: Link), in the order of the Links page's columns.
 *  Which of them a side offers, and which cells exist, is decided by the model. */
enum MatrixLinkAspect
{
  MATRIX_ASPECT_MUTE,
  MATRIX_ASPECT_FILTERS,   // Slot types, parameters and bypass
  MATRIX_ASPECT_GAIN,      // gain and gain bypass
  MATRIX_ASPECT_DELAY,     // delay and delay bypass; Output channels only
  MATRIX_ASPECT_POLARITY,  // Output channels only
  MATRIX_ASPECT_COUNT
};

/*! A Channel whose filter, Source or route differs after a Preset load: it takes the
 *  shared gain ramp (ramp down, wait MATRIX_RAMP_MS, the load's writes, ramp up).
 *  linear is its gain after the load, i.e. the ramp-up value. */
struct MatrixRamp
{
  MatrixChannelKind kind;
  int idx;
  double linear;
};
typedef std::vector<MatrixRamp> MatrixRampSet;

/*! Why a live edit was rejected, or that it was accepted. */
enum MatrixEditStatus
{
  MATRIX_EDIT_OK,
  MATRIX_EDIT_BAD_REQUEST,  // the patch itself is invalid
  MATRIX_EDIT_CONFLICT,     // a Preset switch is in progress or the patch was made against another Preset
  MATRIX_EDIT_BUSY          // the worker queue is full or out of memory; the patch was undone and may be sent again
};

/*! HTTP status of the /matrix reply; 503 for busy, as /preset answers a full worker queue. */
inline int matrixEditHttpStatus( MatrixEditStatus status )
{
  switch( status )
  {
    case MATRIX_EDIT_OK:       return 200;
    case MATRIX_EDIT_CONFLICT: return 409;
    case MATRIX_EDIT_BUSY:     return 503;
    default:                   return 400;
  }
}

/*! Outcome of a live edit; reason is "" when accepted, else the text for the user. */
struct MatrixEditResult
{
  MatrixEditStatus status;
  std::string reason;
  bool ok( void ) const { return status == MATRIX_EDIT_OK; }
};

class MatrixModel
{
public:
  /*! Starts with the Baseline (no writes): no Slots, 0 dB, Buses unmuted on
   *  Bus 1 = Analog 1 and Bus 2 = Analog 2, all Outputs muted and routed from Bus 1. maxDelay: the plugin's
   *  Output delay limit in samples (0 = unknown), capped at MATRIX_MAX_DELAY_SAMPLES.
   *  nbusGain: the Input channels with a gain block (the plugin's busgain entries), which also
   *  select a Source and mute; the Input channels after them are filter-only, Input nbusGain + k
   *  following Input k (ADR 0007). -1 = all. */
  MatrixModel( MatrixPort& port, int nbus, int nout, int nbiquad = 0, int maxDelay = 0, int nbusGain = -1 );

  /*! Applies a patch {"ch":"bus"|"out","idx":n, name (unique among the Channels of its side, see
   *  nameClash(); a name equal to the current one is not checked), mute, gain, source (Input channel), route (Output channel),
   *  gainBypass, and on Outputs only polarity (bool), delayUs (rounded to whole samples, max 40 ms)
   *  and delayBypass,
   *  slot: {"op":"add", type, design, order, freq, q, gain, slope} | {"op":"del","i"} | {"op":"set","i", the same, bypass},
   *  slots: [{type, design, order, freq, q, gain, slope, bypass}, ...] replaces all Slots (Filter file import;
   *  only the Slot ranges and the Biquad budget are checked here, not the file's coefficients)}.
   *  type: "peq" (default), "hp", "lp", "lshelf", "hshelf", "phase"; HP/LP: design "bw" (order 1-8, default)
   *  or "lr" (order 2, 4, 8), default order 2; shelf slope 0.1-1.
   *  SPDIF out: {"ch":"spdif","sel":code} with the left code of one of the offered pairs (stateJson "spdifopts").
   *  Add-on B config: {"ch":"addon","i2c":[addr, reg, data]} (bytes 0-255); written at once, no ramp.
   *  Preset name of the active Preset: {"ch":"preset","name":s} (at most MATRIX_NAME_LEN bytes,
   *  "" = none); no DSP write, Autosaved like any change, stateJson "presetname".
   *  Links of a side ("bus" = Input channels, "out" = Output channels), at most
   *  MATRIX_MAX_BUS_LINKS and MATRIX_MAX_OUT_LINKS:
   *  {"link":{"side":s,"op":"add"}} adds one with the next free default name (Input A.. / Output A..),
   *  {"link":{"side":s,"i":n,"op":"del"}} deletes one, {"link":{"side":s,"i":n,"name":t}} renames one,
   *  {"link":{"side":s,"i":n,"aspect":a,"ch":idx,"on":bool}} ticks or unticks a cell. A Channel is in
   *  at most one Link per aspect; a cell that does not exist or is held by another Link is rejected.
   *  A tick into a column that already has one copies the aspect's values from the column's first
   *  member; unticking and deleting keep every value. An edit of a linked aspect on a member writes
   *  the same values to the other members of that column. stateJson "links" reports per side the
   *  offered aspects and per Link and aspect one cell per Channel: true (ticked), false (free),
   *  "n/a" (no such cell) or "held by <Link name>".
   *  Slots sit on the Channel's biquads in the order added, each taking cost() of them: Butterworth
   *  order n = ceil(n/2), Linkwitz-Riley order n = n/2, everything else 1. An add or a type/order
   *  change that would exceed the budget is rejected.
   *  numberNames (an import): a taken Channel name is numbered instead of refused, see importName().
   *  A filter-only Input channel (index >= nbusGain) takes name, slot and slots only; source,
   *  mute, gain and gainBypass are rejected. Its only Links cell is Filters (the others are "n/a").
   *  Having no gain block, a biquad rewrite on it ramps the audible Output channels routed from it.
   *  route: 0 = Input 1, 1 = Input 2, 2 = Input 1+2, then 3 = Input 3, 4 = Input 4 (as many as
   *  there are Input channels).
   *  An optional "preset" field names the Preset the patch was made against; if it is not
   *  the active one, or a Preset switch is in progress, the patch is a conflict.
   *  A rejected patch changes nothing. */
  MatrixEditResult apply( JsonObject patch, uint32_t nowMs, bool numberNames = false );

  /*! Reject live edits between these calls. The firmware closes this gate
   *  before a Preset switch enters the worker queue, so an edit from the old
   *  Preset cannot be queued behind the selected Preset's full write set.
   *  begin returns false (and changes nothing) if a switch is already in progress. */
  bool beginPresetSwitch( void );
  void endPresetSwitch( void ) { presetSwitching_ = false; }

  /*! The Preset the state belongs to; reported by stateJson() and checked by apply(). */
  void setPreset( int preset ) { preset_ = preset; }
  int preset( void ) const { return preset_; }

  /*! Preset name of the active Preset ("" = none), as in stateJson "presetname". */
  const std::string& presetName( void ) const { return name_; }

  /*! A Channel's Biquad budget and the Output delay limit in samples; fixed at construction. */
  int biquads( void ) const { return nbiquad_; }
  int maxDelay( void ) const { return maxDelay_; }
  /*! True for a filter-only Input channel (no Source, mute or gain, ADR 0007); fixed at construction. */
  bool filterOnly( int bus ) const { return bus >= nbusGain_ && bus < nbus_; }

  /*! Reverts the last accepted apply() (model only, not the DSP writes), e.g. when
   *  the writes could not be queued. A second call does nothing. */
  void undo( void );

  /*! Full state for the web page (Channels plus the selectable lists). A filter-only Input channel
   *  has "after" (the index of the Input channel it follows) and no source, mute, gain or gainBypass.
   *  "routes" labels the Output routes by the shown name of their Input channel, the sum as
   *  "<name 1> + <name 2>"; an Input channel sharing its shown name with another (a stored
   *  Preset from before names were unique) adds its label: "Sub (Input 1)".
   *  Like savePreset() it needs no heap block larger than the text, and throws std::bad_alloc
   *  when out of memory. */
  std::string stateJson( void ) const;

  /*! Coefficients of a Channel's active (not bypassed) biquads for the plot:
   *  {"fs":48000,"bq":[[b0,b1,b2,a1,a2],...]}, rounded to the DSP's 8.24 grid;
   *  H(z) = (b0+b1 z^-1+b2 z^-2) / (1-a1 z^-1-a2 z^-2). "" if there is no such Channel. */
  std::string coeffsJson( const char* ch, int idx ) const;

  /*! A Channel's Filter row for the Filter file export: name, the stored gain, delay and
   *  polarity (whatever their bypass), every Slot with its bypass flag. False if there is no
   *  such Channel. */
  bool filterRow( const char* ch, int idx, FilterFileRow& row ) const;

  /*! Versioned preset JSON (with the Add-on B config as optional "addon": [addr, reg, data]
   *  when it is set; only importPreset() applies it; and the Preset name as optional "name"
   *  when it is not empty: a file without one loads with ""), and its inverse. loadPreset() returns "" or the reason.
   *  On success it writes only the blocks that differ from the current state (each
   *  biquad, gain, delay, polarity, route, Source, SPDIF out), with no ramp; the gain
   *  write of a Channel in the ramp set (if its gain differs) comes after all other
   *  writes. ramp (optional) receives the ramp set: every Channel with a filter,
   *  Source or route difference. On failure nothing is written and the model and
   *  ramp are untouched. A filter-only Input channel holds only name and Slots: it
   *  writes no gain or Source and is never in the ramp set (it has no gain block to ramp);
   *  a filter difference on it puts the Outputs routed from it in the ramp set instead.
   *  Only the current version loads; an older one is rejected (the caller falls back to
   *  the Baseline). */
  std::string savePreset( void ) const;
  std::string loadPreset( const std::string& json, MatrixRampSet* ramp = NULL );

  /*! Preset switch: loads like loadPreset() / loadDefaults() and writes the difference
   *  inside one shared ramp: every Channel of the ramp set that was audible ramps down
   *  to 0, one waitMs( MATRIX_RAMP_MS ), the difference, then every Channel of the ramp
   *  set that is audible after the load ramps up to its gain. Without a ramp-set Channel
   *  this is the plain difference, with no wait. switchPreset() returns "" or the reason;
   *  on failure nothing is written and the model is untouched.
   *  addOn: the new Preset's Add-on B config; written (between the difference and the
   *  ramp up) only if it differs from the current one. NULL or not set: keep the current one.
   *  dip (Preset test label, ADR 0003; only the ParsedPreset switch and switchToDefaults()):
   *  every Output channel joins the ramp set, so every audible Output dips even when the
   *  difference is empty: startHold(), ramp down (Outputs first), waitMs( MATRIX_RAMP_MS ),
   *  the difference, endHold( MATRIX_DIP_MS ), ramp up (Outputs first). The hold starts
   *  before the ramp down, so MATRIX_DIP_MS is the fixed total of ramp down, wait and
   *  difference; the silence itself is that minus the ramp down. The listener cannot tell
   *  the Preset already playing from another one. */
  std::string switchPreset( const std::string& json, const MatrixAddOn* addOn = NULL );
  struct ParsedPreset;
  /*! The same with a file checked by parsePreset() (the file's own Add-on B config is
   *  ignored here: a switch takes it from addOn). */
  void switchPreset( const ParsedPreset& file, const MatrixAddOn* addOn = NULL, bool dip = false );
  void switchToDefaults( const MatrixAddOn* addOn = NULL, bool dip = false );

  /*! The Add-on B config on the hardware, e.g. as written at boot; no write, not a change. */
  void setAddOn( const MatrixAddOn& cfg ) { addOn_ = cfg; }
  /*! The active Preset's Add-on B config, stored by Autosave next to the Preset. */
  const MatrixAddOn& addOn( void ) const { return addOn_; }

  /*! Checks a Preset file without touching the model (no writes, no lock needed: it only
   *  reads the limits fixed at construction). Parses in place: json (NUL-terminated) is
   *  modified. Each Channel is parsed in a document of its own, then the rest; a document is
   *  bounded by the largest valid Channel or rest of this Plugin, whatever the file size.
   *  Returns "" or the reason. Throws std::bad_alloc when out of memory, like everything that
   *  parses a Preset. */
  std::string parsePreset( char* json, ParsedPreset& out ) const;

  /*! Import of an exported Preset file into the active Preset: writes like switchPreset()
   *  (the file's Add-on B config, if it has one, like the addOn argument) and marks the
   *  model changed at nowMs, so Autosave stores it. preset is the Preset the import was
   *  made against; another one, or a Preset switch in progress, is a conflict. A rejected
   *  import changes and writes nothing and keeps the undo record; undo() takes an
   *  accepted one back (model only). The string form parses first. Channels of one side under
   *  the same name (nameClash()) are numbered, see numberDuplicates(); a stored Preset loads
   *  with them as they are (loadPreset(), switchPreset()). */
  MatrixEditResult importPreset( const ParsedPreset& file, int preset, uint32_t nowMs );
  MatrixEditResult importPreset( const std::string& json, int preset, uint32_t nowMs );

  /*! Clear: the active Preset back to the Baseline (Channel names, Links and Preset name
   *  included), written like switchToDefaults() (the difference inside the shared ramp) and
   *  marked changed at nowMs, so Autosave stores it. The Add-on B config stays. preset and
   *  a Preset switch in progress are checked like importPreset(); undo() takes it back. */
  MatrixEditResult clearPreset( int preset, uint32_t nowMs );

  /*! Writes the whole state to the DSP: the Baseline after the DSP program is loaded. */
  void applyAll( void );

  /*! Back to the Baseline and writes all of it (applyAll()), right after the DSP program
   *  upload; no undo, nothing to Autosave. */
  void writeBaseline( void );

  /*! Back to the Baseline, for a Preset slot without a (valid) file; writes the
   *  difference like loadPreset(). */
  void loadDefaults( MatrixRampSet* ramp = NULL );

  /*! True once, MATRIX_SAVE_DELAY_MS after the last change; markSaved() clears it. */
  bool saveDue( uint32_t nowMs ) const;
  bool dirty( void ) const { return dirty_; }
  void markSaved( void );

private:
  void reset( void );
  void saveUndo( void );
  std::string applyPatch( JsonObject patch, uint32_t nowMs, bool numberNames );
  std::string applyLink( JsonObject patch, uint32_t nowMs );
  std::string applyPresetName( JsonObject patch, uint32_t nowMs );

  enum SlotType { SLOT_PEQ, SLOT_HP, SLOT_LP, SLOT_LSHELF, SLOT_HSHELF, SLOT_PHASE };

  struct Slot
  {
    bool bypass;
    SlotType type;
    bool lr;     // HP/LP: Linkwitz-Riley instead of Butterworth
    int order;   // HP/LP: Butterworth 1-8, Linkwitz-Riley 2, 4, 8
    float freq, q, gain;
    float slope;  // Shelves
  };

  static int cost( const Slot& s );
  static int choiceCount( void );
  static Slot choice( int n );  // the n-th selectable type/order, other fields default
  static const char* paramOutOfRange( const Slot& s );  // NULL if freq, q, gain, slope are in range
  static const char* normalizeSlot( Slot& s );  // NULL if the final Slot invariants hold
  static int slotCoefs( const Slot& s, MatrixCoef* out );

  struct Channel
  {
    std::string name;
    bool mute;
    float gain;  // dB
    bool gainBypass;
    bool polarity;     // Outputs only
    int delay;         // samples, Outputs only
    bool delayBypass;  // Outputs only
    int sel;    // Bus: Source code; Output: route
    std::vector<Slot> slots;
  };

  /*! A Link of one side: per aspect the member Channels in tick order (the first is the
   *  reference a new member copies from). */
  struct Link
  {
    std::string name;
    std::vector<int> members[MATRIX_ASPECT_COUNT];
  };
  typedef std::vector<Link> LinkList;  // one side's Links, at most maxLinks()

  bool aspectOffered( MatrixChannelKind side, int aspect ) const;
  bool cellExists( MatrixChannelKind side, int aspect, int ch ) const;
  static int holder( const LinkList& links, int aspect, int ch );  // the Link holding the cell, or -1
  static void copyAspect( int aspect, const Channel& from, Channel& to );
  std::string readLinks( JsonArray arr, MatrixChannelKind side, LinkList& out ) const;
  static size_t maxLinks( MatrixChannelKind side ) { return side == MATRIX_BUS ? MATRIX_MAX_BUS_LINKS : MATRIX_MAX_OUT_LINKS; }
  /*! held receives the "held by" texts the cells point to; it must outlive the JSON document. */
  void putLinks( JsonObject side, MatrixChannelKind kind, std::vector<std::string>& held ) const;
  size_t stateHeadCapacity( void ) const;
  size_t channelDocCapacity( void ) const;
  std::string withChannels( const JsonDocument& head, bool withLimits ) const;
  size_t presetHeadCapacity( void ) const;

  typedef MatrixCoef Coef;

  double linear( const Channel& c ) const;
  static int used( const Channel& c );  // biquads taken by the Slots
  std::string applySlot( JsonObject op, Channel& c ) const;
  std::string editSlot( JsonObject op, Channel& c, int at ) const;
  void stages( const Channel& c, std::vector<Coef>& out ) const;
  void writeStages( MatrixChannelKind kind, int idx, const Channel& c, const Channel* prev );
  struct Snapshot
  {
    Channel bus[MATRIX_MAX_BUS];
    Channel out[MATRIX_MAX_OUT];
  };
  bool needsRamp( const Channel& before, const Channel& after ) const;
  struct ChannelDiff
  {
    MatrixChannelKind kind;
    int idx;
    const Channel& was;
    const Channel& now;
  };
  ChannelDiff diffAt( const Snapshot& before, int n ) const;
  void writeBlocks( const ChannelDiff& d );
  void snapshot( Snapshot& s ) const;
  void rampChannels( const Snapshot& before, bool marked[] ) const;
  void writeChanges( const Snapshot& before );
  /*! How writeDiff() writes: plain (a load; the ramp set goes to ramp, may be NULL) or
   *  inside the shared ramp of a Preset switch (addOn and dip as for switchPreset()). */
  struct DiffWrite
  {
    MatrixRampSet* ramp;
    bool shared;
    const MatrixAddOn* addOn;
    bool dip;
    static DiffWrite plain( MatrixRampSet* ramp ) { DiffWrite w = { ramp, false, NULL, false }; return w; }
    static DiffWrite sharedRamp( const MatrixAddOn* addOn, bool dip = false )
    {
      DiffWrite w = { NULL, true, addOn, dip };
      return w;
    }
  };
  void writeDiff( const Snapshot& before, uint32_t spdifBefore, const DiffWrite& how );
  std::string load( const std::string& json, const DiffWrite& how );
  void applyParsed( const ParsedPreset& p, const DiffWrite& how );
  /*! A Channel list of a Preset file: its length and the reason of its first bad Channel ("" = none). */
  struct ChannelListResult
  {
    int count = 0;
    std::string reason;
  };
  std::string splitPreset( char* json, ParsedPreset& out, ChannelListResult lists[] ) const;
  std::string parseChannels( JsonScan& scan, MatrixChannelKind side, JsonDocument& doc, ParsedPreset& out, ChannelListResult& list ) const;
  void resetTo( const DiffWrite& how );
  /*! after >= 0: a filter-only Input channel following Input after + 1; it has no Source, mute or gain. */
  void putChannel( JsonObject o, const Channel& c, const char* selKey, bool withLimits, int after = -1 ) const;
  std::string readChannel( JsonObject o, MatrixChannelKind kind, int idx, Channel& c ) const;

  MatrixPort& port_;
  int nbus_, nout_, nbiquad_;
  int nbusGain_;  // Input channels with Source, gain and mute; the rest are filter-only
  /*! filterOnly() for a Channel of either side: an Output channel never is. */
  bool filterOnly( MatrixChannelKind kind, int idx ) const { return kind == MATRIX_BUS && filterOnly( idx ); }
  /*! The Channels of a side and their count. */
  int channelCount( MatrixChannelKind kind ) const { return kind == MATRIX_BUS ? nbus_ : nout_; }
  Channel* channels( MatrixChannelKind kind ) { return kind == MATRIX_BUS ? bus_ : out_; }
  const Channel* channels( MatrixChannelKind kind ) const { return kind == MATRIX_BUS ? bus_ : out_; }
  /*! The Input channel a filter-only Input channel follows (ADR 0007), -1 for one with a gain block. */
  int followed( int bus ) const { return bus < nbusGain_ || nbusGain_ == 0 ? -1 : ( bus - nbusGain_ ) % nbusGain_; }
  /*! The UI label and default name of an Input channel: "Input 1", "Input 2"; a filter-only one
   *  is shown as the k-th one after the Input it follows: Input 3/4 are "Input 1.1"/"Input 2.1". */
  void busLabel( int bus, char* buf, size_t size ) const;
  /*! The default label of a Channel of either side: busLabel() or "Output n". */
  std::string label( MatrixChannelKind kind, int idx ) const;
  /*! The name a Channel is shown by: its Channel name, or its label when the name is empty. */
  std::string shownName( MatrixChannelKind kind, int idx, const Channel& c ) const;
  /*! "" if Channel idx of a side may be named name among the Channels list of that side, else
   *  the reason naming the Channel that holds it. Names are compared ignoring case and leading
   *  and trailing spaces; another Channel's label is always taken (an empty name falls back to it). */
  std::string nameClash( MatrixChannelKind kind, const Channel* list, int idx, const std::string& name ) const;
  /*! Names Channel idx after an imported Filter file. A taken name is numbered: "Woofer" on
   *  another Channel makes that one "Woofer (1)" and this one "Woofer (2)". With a "Woofer (n)"
   *  on the side a further one gets the highest number + 1, except that a Channel already
   *  numbered that way keeps its name. "Woofer (2)" counts as number 2 of "Woofer". */
  void importName( MatrixChannelKind kind, int idx, const std::string& name );
  /*! Numbers the Channels of a side that share a name, in Channel order: "Sub (1)", "Sub (2)".
   *  A name that is another Channel's label starts at (2); the Channel with the label keeps it.
   *  last >= 0: only the Channels named like Channel last, which is numbered after the others. */
  void numberDuplicates( MatrixChannelKind kind, int last );
  /*! The next free "base (n)" for Channel idx: 1 if first and free, else the highest number
   *  of the other Channels + 1, at least 2. */
  std::string nextNumberedName( MatrixChannelKind kind, int idx, const std::string& base, bool first ) const;
  /*! Inputs of the Outputs' route mux, in mux order: Input 1, Input 2, Input 1+2, then the
   *  Input channels after Input 2 (Input 3, Input 4). */
  int numRoutes( void ) const { return nbus_ >= 2 ? nbus_ + 1 : nbus_; }
  /*! The Input channel a route takes, -1 for the Input 1+2 sum. */
  int routeBus( int route ) const { return route < 2 ? route : route == 2 ? -1 : route - 1; }
  int maxDelay_;  // samples: the plugin's maxdly, at most MATRIX_MAX_DELAY_SAMPLES
  Channel bus_[MATRIX_MAX_BUS];
  Channel out_[MATRIX_MAX_OUT];
  LinkList links_[MATRIX_CHANNEL_KINDS];  // by MatrixChannelKind
  uint32_t spdif_;  // left code of the SPDIF out pair
  MatrixAddOn addOn_;
  std::string name_;  // Preset name, "" = none
  bool dirty_;
  uint32_t lastChange_;
  bool presetSwitching_;
  int preset_;

  struct Undo
  {
    bool valid;
    uint32_t spdif;
    MatrixAddOn addOn;
    std::string name;
    Channel bus[MATRIX_MAX_BUS];
    Channel out[MATRIX_MAX_OUT];
    LinkList links[MATRIX_CHANNEL_KINDS];  // by MatrixChannelKind
    bool dirty;
    uint32_t lastChange;
  } undo_;

public:
  /*! A Preset file checked by parsePreset(), ready for switchPreset() or importPreset(). */
  struct ParsedPreset
  {
    Channel bus[MATRIX_MAX_BUS];
    Channel out[MATRIX_MAX_OUT];
    LinkList links[MATRIX_CHANNEL_KINDS];  // by MatrixChannelKind
    uint32_t spdif;
    MatrixAddOn addOn;  // the file's optional "addon"; not set: keep the current config
    std::string name;   // the file's optional Preset "name"; "" if it has none
  };
};

#endif
