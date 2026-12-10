#pragma once

#define WAV_CHANNELS          2           // do not change, not implemented
#define MAX_CONFIG_LINE_LEN   256         // 4 < x < 256 , must be divisible by 4, no need to change this
#define STR_LEN               MAX_CONFIG_LINE_LEN

#include <vector>
#include <FixedString.h>
#include "voice.h"
#include "sdmmc.h"
#include "adaptive_polyphony.h"
#include "sfz_parser.h"
#include "sfz_selection.h"



enum eVoiceAlloc_t  { VA_OLDEST, VA_MOST_QUIET, VA_PERCEPTUAL, VA_NUMBER }; // not implemented
enum eVeloCurve_t   { VC_LINEAR, VC_CUSTOM, VC_SOFT1, VC_SOFT2, VC_SOFT3, VC_HARD1, VC_HARD2, VC_HARD3, VC_CONST, VC_NUMBER }; // VC_LINEAR, VC_CUSTOM implemented
enum eItem_t        { P_NUMBER, P_NAME, P_MIDINOTE, P_OCTAVE, P_SEPARATOR, P_VELO, P_INSTRUMENT }; // filename template elements 
enum eInstr_t       { SMP_MELODIC, SMP_PERCUSSIVE }; 
enum eSection_t     { S_NONE, S_SAMPLESET, S_FILENAME, S_NOTE, S_RANGE, S_GROUP };

using str8_t    = FixedString<8>; 
using str20_t   = FixedString<20>;
using str64_t   = FixedString<64>;
using str256_t  = FixedString<STR_LEN>;
using variants_t = std::vector<str20_t>;

typedef struct {
  uint8_t     first  = 0     ;       // lowest midi note in range
  uint8_t     last   = 127     ;       // highest midi note in range
  str20_t     instr       = "";
  bool        noteoff     = true;
  float       speed       = 1.0f;
  int         velo_layer  = -1;
  int         limit_same  = 2;
  float       attack_time   = 0.0f;
  float       decay_time    = 8.0f;
  float       sustain_level = 0.0f;
  float       release_time  = 0.2f;
  eLoopType_t loop_type     = LOOP_NONE;
  int32_t     loop_start    = -1; // INI override, PCM frame index
  int32_t     loop_end      = -1; // INI override, exclusive PCM frame index
  inline void clear(eInstr_t t) {
    first         = 0;
    last          = 127;
    instr         = "";
    velo_layer    = -1;
    noteoff       = (t != SMP_PERCUSSIVE) ;
    speed         = 1.0f;
    limit_same    = 2;
    attack_time   = 0.0f;
    decay_time    = 8.0f;
    sustain_level = 0.0f;
    release_time  = 0.2f;
    loop_type     = LOOP_NONE;
    loop_start    = -1;
    loop_end      = -1;
  }
} ini_range_t;

typedef struct {
  str8_t      name[2]       ;       // sharp (#) and flat (b) variants
  int         octave        ;       // octave number (-1 to 9)
  float       freq          ;       // calculated frequency for each midi note (A4=440Hz)
  float       tuning        = 1.0f; // 0.9 = 10% lower, 1.1 = 10% higher
  int         transpose     = 0;    // +/- semitones
  bool        noteoff       = true; // should it handle note off messages
  int         group         = -1;
  int         limit_same    = 2;
  float       attack_time   = 0.0f;
  float       decay_time    = 8.0;
  float       sustain_level = 0.0f;
  float       release_time  = 0.2f;
  eLoopType_t loop_type     = LOOP_NONE;
  int32_t     loop_start    = -1;
  int32_t     loop_end      = -1;
} midikey_t;

typedef struct {
  eItem_t     item_type;
  str20_t     item_str;
} template_item_t;


const str8_t notes[2][12]= {
  {"C","C#","D","D#","E","F","F#","G","G#","A","A#","B"},
  {"C","Db","D","Eb","E","F","Gb","G","Ab","A","Bb","B"}
}; 
  
class SamplerEngine {
  
  public:
    SamplerEngine() {}; 
    void            init(SDMMC_FAT32* Card);
    void            initKeyboard();
    void            fadeOut(int id);
    void            getSample(float& sampleL, float& sampleR);
    fname_t         getFolderName(int id) {
      if (id < 0 || id >= int(_folders.size())) return fname_t();
      const fpath_t& path = _folders[id];
      return fname_t(path.substring(path.lastIndexOf('/') + 1).c_str());
    }
    fname_t         getCurrentFolder()                    { return _currentFolder; }
    int             getActiveVoices();
    int             getFolderCount() const { return _sampleSetsCount; }
    int             getFolderId() const { return _currentFolderId; }
    str64_t         getTitle() const { return _title; }
    bool            isInstrumentReady() const { return _instrumentReady; }
    int             getVoiceLimit() const { return _maxVoices; }
    bool            getSustain() const { return _sustain != 0; }
    bool            needsRefill();
    uint32_t        getUnderruns() const;
    uint32_t        getReadErrors() const;
    uint32_t        getCpuPressure() const { return _cpuPressure.load(std::memory_order_relaxed); }
    void calibrationPrepare(sfz::Document& previous,uint8_t& sustain,int& pitch);
    void calibrationRestore(const sfz::Document& previous,uint8_t sustain,int pitch);
    unsigned calibrationKeys(uint8_t* keys);
    uint8_t beginCalibrationVoiceLimit(uint8_t limit);
    void restoreCalibrationVoiceLimit(uint8_t previous);
    // Independent output volume; INI AMPLIFY remains sample-set gain.
    void            setMasterVolume(float v) { _masterVolume.store(fminf(1.0f, fmaxf(0.0f, v)), std::memory_order_relaxed); }
    float           getMasterVolume() const { return _masterVolume.load(std::memory_order_relaxed); }
    void            freeSomeVoices();
    void            allNotesOff(bool immediate = false);
    void            printStreamStats();
    int             scanRootFolder();                       // scans root folder for sample directories, returns count of valid sample folders, -1 if error
    void            loadInstrument(uint8_t noteLow=0, uint8_t noteHigh=127); // loads config and prepares samples from the current folder
    inline void     setSampleRate(unsigned int sr)        { if (sr > 1) _sampleRate = sr; }
    inline void     setRootFolder(const fname_t& rf)      { _rootFolder = rf; }
    void            setMaxVoices(byte mv);
    void            updateAdaptivePolyphony();
    void IRAM_ATTR  noteCpuPressure() { _cpuPressure.fetch_add(1, std::memory_order_relaxed); }
    inline void     setVoiceAllocMethod(eVoiceAlloc_t va) { _voiceAllocMethod = va ; }
    inline bool     setCurrentFolder(int folder_id);        // false leaves an empty, selectable instrument
    inline void     setNextFolder();                        // sets current folder to the next dir which was found during scanFolders()
    inline void     setPrevFolder();                        // sets current folder to the previous dir which was found during scanFolders()
    inline void     setSustain(bool onoff)                ;
    void setSustainCc(uint8_t value) { setSustain(value >= 64); _sfzCC64=value; }
    bool handleSfzCC(uint8_t number,uint8_t value);
    inline void     setPitch(int num)                     ; // -8192 .. 8191
    inline void     setDelaySendLevel(float val)          {_sendDelay = val;}
    inline void     setReverbSendLevel(float val)         {_sendReverb = val;}
    inline void     setVolume(float val)                  {_amp = val;}
    inline void     setPano(float val)                    {_pano = val;}
    inline float    getDelaySendLevel()                   {return _sendDelay;}
    inline float    getReverbSendLevel()                  {return _sendReverb;}
    inline float    getVolume()                           {return _amp;}
    inline float    getPano()                             {return _pano;}
    
    void            storeGroup( variants_t& vars );
    void            setSustainLevel(float seconds);
    void            setAttackTime(float seconds);
    void            setDecayTime(float seconds);
    void            setReleaseTime(float seconds);
    inline void     noteOn(uint8_t midiNote, uint8_t velocity);
    inline void     noteOff(uint8_t midiNote, Adsr::eEnd_t end_type = Adsr::END_REGULAR);
    void            fillBuffer();
    
  private:
    int _pitchBend = 0;
    std::atomic<float> _masterVolume{1.0f};
    std::atomic<uint32_t> _cpuPressure{0};
    // Cumulative diagnostic counters; accessed only by ControlTask.
    uint32_t        _stealsImmediate = 0, _stealsPolyphony = 0, _stealsSameNote = 0;
    SDMMC_FAT32*    _Card;
    inline int      assignVoice(byte midi_note, byte midi_velocity);    // returns id of a slot to use for a new note
    void            parseIni();                  // loads config from current folder, determining how wav files spread over the notes/velocities
    void            scanInstruments(const fpath_t& directory, unsigned depth);
    bool            resolveEntry(const fpath_t& path, entry_t& entry);
    bool            loadSfz(const fpath_t& path);
    void            noteOnSfz(uint8_t note, uint8_t velocity);
    void            startSfzVoice(unsigned slot, const sample_t&, uint8_t note, uint8_t velocity,uint16_t candidate=UINT16_MAX);
    uint32_t        trimSfzNoteVoices(uint8_t note,unsigned incoming);
    void            clearSfzParameters();
    void            prepareLoopCaches();
    bool            _sfzInstrument = false;
    bool            _instrumentReady = false; // control-task status, never read by renderer
    sfz::Parameters* _sfzParameters = nullptr; // ControlTask only, exact-sized allocation
    uint16_t        _sfzParameterCount = 0;
    sfz::Candidate<sample_t>* _sfzCandidates = nullptr; // PSRAM, read only on Core1
    uint16_t _sfzCandidateCount = 0, _sfzKeyOffsets[129]{};
    uint16_t _sfzVoiceOffBy[MAX_POLYPHONY]{};
    bool _sfzVoiceNormalOff[MAX_POLYPHONY]{};
    uint8_t _sfzCC64 = 0;
    sfz::Document _sfzControls;
    uint16_t _sfzVoiceParams[MAX_POLYPHONY]{}; // Core1 only
    uint16_t _sfzVoiceCandidate[MAX_POLYPHONY]{},_sfzVoiceGroup[MAX_POLYPHONY]{};
    uint32_t _sfzRandom = 0x9e3779b9u, _sfzLayerOverflows = 0, _sfzMaxSelectUs = 0;
    bool            parseFilenameTemplate(str256_t& line);
    void            processNameParser(entry_t* entry);
    eSection_t      parseSection( str256_t& val );
    bool            parseBoolValue( str256_t& val );
    float           parseFloatValue( str256_t& val );
    int             parseIntValue( str256_t& val );
    eInstr_t        parseInstrType( str256_t& val );
    variants_t      parseVariants( str256_t& val); 
    void            parseLimits( str256_t& val); 
    void            parseWavHeader(entry_t* entry, sample_source_t& source);
    void            applyRange(ini_range_t& range);
    void            finalizeMapping();
    void            buildVeloCurve();
    uint8_t         mapVelo(uint8_t velo);
    uint8_t         unMapVelo(uint8_t mappedVelo);
    void            resetSamples();
    uint8_t         midiNoteByName(str8_t noteName);
    void            printMapping();
    sample_t WORD_ALIGNED_ATTR       _sampleMap[128][MAX_VELOCITY_LAYERS];
    std::vector<sample_source_t>     _sampleSources;
    midikey_t       _keyboard[128];
    uint8_t         _groups[128][ ( ( MAX_NOTES_PER_GROUP - 1 ) * MAX_GROUPS_CROSSES ) ];      // each of 128 elements contains notes to shoot when it starts
    float           _ampCurve[128];       // velocity to amplification mapping [0.0 ... 1.0] to make seamless velocity response curve
    eVeloCurve_t    _veloCurve            = VC_LINEAR;
    uint8_t         _veloMap[128];
    uint8_t         _veloLayers           = 1;
    float           _divVeloLayers        = 1.0f;
    int             _sampleRate           = SAMPLE_RATE;
    uint8_t         _sampleChannels       = WAV_CHANNELS; // 2 = stereo, 1 = mono : use or not stereo data in sample files
    uint8_t         _maxVoices            = MAX_POLYPHONY;
    uint8_t         _allocatedVoices      = 0; 
    AdaptivePolyphony _adaptivePolyphony;
    int             _limitSameNotes       = MAX_SAME_NOTES;
    fname_t         _rootFolder           ;
    volatile int    _currentFolderId      = 0;
    fname_t         _currentFolder        ;
    int             _sampleSetsCount      = 0;    
    float           _sendDelay            = 0.3f;
    float           _sendReverb           = 0.3f;
    float           _amp                  = 0.9f;
    float           _pano                 = 0.5f;
    float           _attackTime           = 0.0f;
    float           _decayTime            = 0.05f;
    float           _releaseTime          = 8.0f;
    float           _sustainLevel         = 1.0f;
    float           _speed                = 1.0f;
    int             _pitchBendSemitones   = 2;
    eVoiceAlloc_t   _voiceAllocMethod     = VA_OLDEST; // not implemented, VA_PERCEPTUAL is gonna be the only one
    int             _parser_i             = 0;
    uint32_t            _normalized           = false;
    uint32_t            _sustain              = false;
    eInstr_t        _type                 = SMP_MELODIC;
    str64_t         _title                = "";
    Voice WORD_ALIGNED_ATTR          Voices[MAX_POLYPHONY]  ;
    variants_t      _veloVars              ;
    std::vector<fpath_t>          _folders ; // preset locations, never used for audio refill
    std::vector<template_item_t>  _template;
    std::vector<ini_range_t>      _ranges  ;
};

