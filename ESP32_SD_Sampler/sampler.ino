#include "sampler.h"
#include "sdmmc_file.h"

void SamplerEngine::init(SDMMC_FAT32* Card){
  _Card = Card;
  bool good=true;
  _rootFolder = ROOT_FOLDER;
  _limitSameNotes = MAX_SAME_NOTES;
  _maxVoices = MAX_POLYPHONY;
  int num_sets = scanRootFolder();
  for (int i = 0; i < num_sets; i++) {
    ESP_LOGI("","Folder %d : %s" , i ,_folders[i].c_str());
  }
  ESP_LOGI("","Total %d folders with samples found\r\n", num_sets);
  initKeyboard();
  for (int i = 0 ; i < MAX_POLYPHONY ; i++) {
    ESP_LOGI("","Voice %d: ", i);
    // sustain is global and needed for every voice, so we just pass a pointer to it.
    if (!Voices[i].init(Card, &_sustain, &_normalized)) {
      _maxVoices = i;
      break;
    }
    Voices[i].my_id = i;
    _allocatedVoices = i + 1;
  }
  _maxVoices = _allocatedVoices;
  _adaptivePolyphony.reset(_allocatedVoices, getUnderruns(), _cpuPressure.load(), millis());
  if (!_allocatedVoices) {
    ESP_LOGE("SAMPLER", "No audio buffers available");
  }
  if (num_sets > 0) {
    setSampleRate(SAMPLE_RATE);
    ESP_LOGI("","+++");
  } else {
    ESP_LOGE("SAMPLER", "No instruments found; controls remain available");
  }
  setReverbSendLevel(0.2f);
  setDelaySendLevel(0.0f);
}

int SamplerEngine::scanRootFolder() {
  _rootFolder = ROOT_FOLDER;
  _folders.clear();
  scanInstruments("", 0);
  _sampleSetsCount = int(_folders.size());
  return _sampleSetsCount;
}

inline int SamplerEngine::assignVoice(byte midi_note, byte velo){
  float maxVictimScore = 0.0;
  float minAmp = 1.0e30;
  int id = 0;
  for (int i = 0 ; i < _maxVoices ; i++) {
    if (!Voices[i].isActive()){
   //   ESP_LOGI("","SAMPLER: First vacant voice");
      return (int)i;
    }
  }  

  for (int i = 0 ; i < _maxVoices ; i++) {
    if (Voices[i].getKillScore() > maxVictimScore){
      maxVictimScore = Voices[i].getKillScore();
      id = i;
    }
  }
  return id;
}

inline void SamplerEngine::noteOn(uint8_t midiNote, uint8_t velo){
  if (midiNote > 127 || !_instrumentReady || !_allocatedVoices) return;
  if (!velo) { noteOff(midiNote); return; }
  if(_sfzInstrument && _sfzControls.keyEvent(midiNote,true)) return;
  if (_sfzCandidates) { noteOnSfz(midiNote,velo); return; }
  int i = assignVoice(midiNote, velo);
  const uint8_t layer=mapVelo(velo);
  if(layer>=MAX_VELOCITY_LAYERS) return; // uncovered SFZ velocity, not a map index
  const sample_t& smp = _sampleMap[midiNote][layer];
  for (int n = 0; n < (( MAX_NOTES_PER_GROUP - 1 ) * MAX_GROUPS_CROSSES ); n++ ) {
    if (_groups[midiNote][n] == 255) break;    // terminate
    ESP_LOGD("","SAMPLER: GROUP KILL: %d", _groups[midiNote][n]);
    noteOff(_groups[midiNote][n], Adsr::END_SEMI_FAST);      // provide exclusivity
  }
  if (smp.source != INVALID_SAMPLE_SOURCE && smp.source < _sampleSources.size()) {
    if (_sfzInstrument) {
      startSfzVoice(unsigned(i),smp,midiNote,velo);
    } else {
      if (Voices[i].isActive()) ++_stealsImmediate;
      Voices[i].end(Adsr::END_NOW);
      Voices[i].setAttackTime(_keyboard[midiNote].attack_time);
      Voices[i].setDecayTime(_keyboard[midiNote].decay_time);
      Voices[i].setReleaseTime(_keyboard[midiNote].release_time);
      Voices[i].setSustainLevel(_keyboard[midiNote].sustain_level);
      Voices[i].start(_sampleSources[smp.source], smp, midiNote, velo);
    }
  } else {
    ESP_LOGD("","SAMPLER: no sample assigned");
    return;
  }
}

inline void SamplerEngine::noteOff(uint8_t midiNote, Adsr::eEnd_t end_type ){
  if (midiNote > 127) return;
  if(_sfzInstrument) _sfzControls.keyEvent(midiNote,false);
  if (_keyboard[midiNote].noteoff || end_type!= Adsr::END_REGULAR) {
    for (int i = 0 ; i < MAX_POLYPHONY ; i++) {
      if (Voices[i].getMidiNote() == midiNote && Voices[i].isActive() &&
          (end_type != Adsr::END_REGULAR || !Voices[i].ignoresNoteOff())) {
        // ESP_LOGI("","SAMPLER: NOTE OFF Voice %d note %d ", i, midiNote);
        Voices[i].setPressed(false);
        Voices[i].end(end_type);
      }
    }
  }
}


inline void SamplerEngine::setSustain(bool onoff) {
  _sfzCC64=onoff ? 127 : 0;
  _sustain = onoff; 
  // ESP_LOGI("","SAMPLER: sustain: %d", onoff);
  if (!onoff) {
    for (int i = 0 ; i < MAX_POLYPHONY ; i++) {
      if (Voices[i].isActive() && Voices[i].getMidiNote() < 128 && _keyboard[Voices[i].getMidiNote()].noteoff) {
        Voices[i].end(Adsr::END_REGULAR);   
      }
    }
  }
}


void SamplerEngine::setAttackTime(float val) {
  for (unsigned i = 0; i < _sfzParameterCount; ++i) _sfzParameters[i].attack = val;
  for (int i = 0 ; i < 128; i++ ) {
    _keyboard[i].attack_time = val;
  }
#ifdef ADSR_LIVE_UPDATE
  for (int i = 0 ; i < MAX_POLYPHONY ; i++) {
    Voices[i].setAttackTime(val);
  }
#endif
}

void SamplerEngine::setDecayTime(float val) {
  for (unsigned i = 0; i < _sfzParameterCount; ++i) _sfzParameters[i].decay = val;
  for (int i = 0; i < 128; i++) {
    _keyboard[i].decay_time = val;
  }
#ifdef ADSR_LIVE_UPDATE
  for (int i = 0 ; i < MAX_POLYPHONY ; i++) {
    Voices[i].setDecayTime(val);
  }
#endif
}

void SamplerEngine::setReleaseTime(float val) {
  for (unsigned i = 0; i < _sfzParameterCount; ++i) _sfzParameters[i].release = val;
  for (int i = 0; i < 128; i++) {
    _keyboard[i].release_time = val;
  }
#ifdef ADSR_LIVE_UPDATE
  for (int i = 0 ; i < MAX_POLYPHONY ; i++) {
    Voices[i].setReleaseTime(val);
  }
#endif
}

void SamplerEngine::setSustainLevel(float val) {
  for (unsigned i = 0; i < _sfzParameterCount; ++i) _sfzParameters[i].sustainLevel = val;
  for (int i = 0; i < 128; i++) {
    _keyboard[i].sustain_level = val;
  }
#ifdef ADSR_LIVE_UPDATE
  for (int i = 0 ; i < MAX_POLYPHONY ; i++) {
    Voices[i].setSustainLevel(val);
  }
#endif
}

uint8_t SamplerEngine::mapVelo(uint8_t velo) {
  switch(_veloCurve) {
    case VC_LINEAR:
      return (uint8_t)((float)velo * (float)_veloLayers * DIV_128);
    case VC_CUSTOM:
      return _veloMap[velo];
    default: 
      return _veloLayers-1;
    return 0;
  }
}

uint8_t SamplerEngine::unMapVelo(uint8_t mappedVelo) {
  switch(_veloCurve) {
    case VC_LINEAR:
      return (uint8_t)(127.0 * (float)mappedVelo * _divVeloLayers) ;
    default: 
      return 90;
    return 0;
  }
}

void IRAM_ATTR SamplerEngine::fillBuffer() {
  // search and fill the most hungry buffer
  uint32_t hungerMax;
  uint32_t hunger;
  int iToFeed;
  hunger = hungerMax = 0;
  iToFeed = 0;
  for (int i=0; i<_allocatedVoices; i++) {
    hunger = Voices[i].hunger();
    if (hunger > hungerMax) {
      hungerMax = hunger;
      iToFeed = i;
    }
  }
  if (hungerMax) Voices[iToFeed].feed(); 
  // ESP_LOGI("","SAMPLER: Fed voice id=%d hunger=%d", iToFeed, hunger);
}


inline bool SamplerEngine::setCurrentFolder(int folder_id) {
  if (!patchLevelBeforeLoad()) return false;
  struct LoadLevel {
    SamplerEngine& sampler;
    ~LoadLevel() { patchLevelLoaded(sampler.isInstrumentReady() ? sampler._folders[sampler._currentFolderId].c_str() : nullptr); }
  } level{*this};
  resetSamples();
  if (!_sampleSetsCount) { _title = "No instruments"; return false; }
  folder_id = constrain(folder_id, 0, _sampleSetsCount-1); // just in case
  _currentFolder = getFolderName(folder_id);
  _currentFolderId = folder_id;
  if (!_allocatedVoices) { _title = "No audio buffers"; return false; }
  ESP_LOGI("", " folder_id %d name: %s", folder_id , _folders[folder_id].c_str());
  initKeyboard();               // it resets _keyboard[] which holds key-specific parameters
  fpath_t lower = _folders[folder_id]; lower.toLowerCase();
  if (lower.endsWith(".sfz")) {
    if (!loadSfz(_folders[folder_id])) {
      resetSamples();
      _title = "SFZ load failed";
      return false;
    }
    prepareLoopCaches();
    samplerMemoryReport("sfz_ready");
    return _instrumentReady = true;
  }
  entry_t directory;
  if (!resolveEntry(_folders[folder_id], directory) || !directory.is_dir) {
    _title = "Preset missing"; return false;
  }
  _Card->setCurrentDir(directory.name);
  parseIni();                   // this will read the sampler.ini file and prepare name template along with other parameters
  _Card->rewindDir();
  while (true) {                // iterate thru the selected directory
    entry_t* entry = _Card->nextEntry();
    if (entry->is_end) break;
    if (!entry->is_dir) {
      processNameParser(entry); // parse filenames basing on a prepared template
    }
  }
  finalizeMapping();  // fill the gaps when we don't have dedicated samples for some pitches or velocity layers
  for (const auto& row : _sampleMap) for (const auto& cell : row)
    if (cell.speed > 0 && cell.source < _sampleSources.size() &&
        _sampleSources[cell.source].data_size) _instrumentReady = true;
  if (!_instrumentReady) { resetSamples(); _title = "No playable samples"; }
  else prepareLoopCaches();
  ESP_LOGI("SAMPLER", "mapping: sources=%u cell=%u table=%u bytes",
           unsigned(_sampleSources.size()), unsigned(sizeof(sample_t)),
           unsigned(sizeof(_sampleMap)));
  samplerMemoryReport("ini_ready");
 // printMapping();
  return _instrumentReady;
}

void SamplerEngine::prepareLoopCaches() {
  uint32_t frames=0;
  auto include=[&](const sample_t& cell) {
    if(cell.source<_sampleSources.size() && cell.loop_mode!=LOOP_NONE && cell.loop_last_smp>cell.loop_first_smp)
      frames=max(frames,min(VOICE_BUFFER_FRAMES,cell.loop_last_smp-cell.loop_first_smp));
  };
  if(_sfzCandidates) for(unsigned i=0;i<_sfzCandidateCount;++i) include(_sfzCandidates[i].mapping);
  else for(const auto& row:_sampleMap) for(const auto& cell:row) include(cell);
  unsigned missing=0;
  for(unsigned i=0;i<_allocatedVoices;++i) if(!Voices[i].prepareLoopCache(frames)) ++missing;
  ESP_LOGI("MEM","loop_prefix_frames=%lu voices=%u optional_cache_missing=%u PSRAM only",
      (unsigned long)frames,unsigned(_allocatedVoices),missing);
}

void SamplerEngine::calibrationPrepare(sfz::Document& previous,uint8_t& sustain,int& pitch) {
  previous=_sfzControls;sustain=_sfzCC64;pitch=_pitchBend;
  allNotesOff(true);
  _sfzControls=previous;
  memset(_sfzControls.held,0,sizeof(_sfzControls.held));
  _sfzControls.set(7,100);_sfzControls.set(64,0);
  setSustainCc(0);setPitch(0);
}
uint8_t SamplerEngine::beginCalibrationVoiceLimit(uint8_t limit) {
  const uint8_t previous=_maxVoices;
  _maxVoices=min(_maxVoices,limit);return previous;
}
void SamplerEngine::restoreCalibrationVoiceLimit(uint8_t previous) {
  _maxVoices=min(previous,_allocatedVoices);
  _adaptivePolyphony.resumeCounters(getUnderruns(),getCpuPressure(),millis());
}
void SamplerEngine::calibrationRestore(const sfz::Document& previous,uint8_t sustain,int pitch) {
  allNotesOff(true);
  _sfzControls=previous;
  memset(_sfzControls.held,0,sizeof(_sfzControls.held)); // interrupted notes never resume
  setSustainCc(sustain);setPitch(pitch);
}
unsigned SamplerEngine::calibrationKeys(uint8_t* keys) {
  unsigned count=0;
  for(unsigned n=0;n<128;++n) {
    if(_sfzInstrument && (_sfzControls.switchMask[n>>3]&(1u<<(n&7)))) continue;
    bool playable=false;
    if(_sfzCandidates) {
      for(unsigned i=_sfzKeyOffsets[n];i<_sfzKeyOffsets[n+1];++i) {
        auto s=_sfzCandidates[i].selection;
        s.length=s.position=1;s.step=0;s.lowRandom=0;s.highRandom=1;
        if(sfz::matchesSelection(s,127,_sfzControls,0.5f) &&
           sfz::staticFade(s,n,127)>0 && sfz::controllerFade(s,_sfzControls)>0) { playable=true;break; }
      }
    } else {
      const uint8_t layer=mapVelo(127);
      if(layer<MAX_VELOCITY_LAYERS) {
        const auto& cell=_sampleMap[n][layer];
        playable=cell.speed>0 && cell.source<_sampleSources.size();
      }
    }
    if(playable) keys[count++]=uint8_t(n);
  }
  return count;
}


inline void SamplerEngine::setNextFolder() {
  if (patchLevelBusy()) return;
  _currentFolderId++;
  if (_currentFolderId > _sampleSetsCount-1) _currentFolderId = 0;
  setCurrentFolder(_currentFolderId);
}

inline void SamplerEngine::setPrevFolder() {
  if (patchLevelBusy()) return;
  _currentFolderId--;
  if (_currentFolderId < 0) _currentFolderId = _sampleSetsCount - 1;
  setCurrentFolder(_currentFolderId);
}

void SamplerEngine::initKeyboard() {
  for (int i=0; i<128; ++i) {
    _keyboard[i] = midikey_t{};
    _keyboard[i].freq         = (440.0f / 32.0f) * pow(2, ((float)(i - 9) / 12.0f));
    _keyboard[i].octave       = (i / 12) -1;
    _keyboard[i].name[0]      = notes[0][i%12];
    _keyboard[i].name[1]      = notes[1][i%12];
    _keyboard[i].transpose    = 0;
    _keyboard[i].noteoff      = true;
    //_keyboard[i].velo_layer   = 1;
    _keyboard[i].tuning       = 1.0f;
    // ESP_LOGI("","%d:\t%s\t%s\t%d\t%7.3f", i, _keyboard[i].name[0].c_str(), _keyboard[i].name[1].c_str(), _keyboard[i].octave, _keyboard[i].freq);
  }
}

void SamplerEngine::resetSamples() {
  _instrumentReady = false;
  _title = "";
  _maxVoices = _allocatedVoices;
  _adaptivePolyphony.reset(_allocatedVoices, getUnderruns(), _cpuPressure.load(), millis());
  _sustain = false;
  _sfzCC64=0;
  _amp = 1.0;
  _attackTime   = 0.0f;
  _decayTime    = 0.1f;
  _sustainLevel = 1.0f;
  _releaseTime  = 8.0f;
  for (int i = 0 ; i < MAX_POLYPHONY ; i++) {
    Voices[i].end(Adsr::END_NOW);    
    Voices[i].prepareLoopCache(0); // return optional previous-preset storage before loading
  }
  // Voices hold pointers into this vector; invalidate them only after every
  // renderer has completed its END_NOW handshake.
  _sampleSources.clear();
  clearSfzParameters();
  for (int i = 0; i<MAX_VELOCITY_LAYERS; i++) {
    for (int j = 0; j<128; j++) {
      _sampleMap[j][i] = sample_t{};
    }
  }
}

int SamplerEngine::getActiveVoices() {
  int n=0;
  for (int i = 0 ; i < MAX_POLYPHONY ; i++) {
    if (Voices[i].isActive()) n++;    
  }
  return n;
}

void SamplerEngine::getSample(float& sampleL, float& sampleR){
  float sL = 0.0f;
  float sR = 0.0f;
  sampleL = 0.0f;
  sampleR = 0.0f;
  for (int i = 0; i < _allocatedVoices; i++) {
    Voices[i].getSample(sL, sR);
    sampleL = sampleL + sL;
    sampleR = sampleR + sR;    
  }  
}

void SamplerEngine::freeSomeVoices() {
  int id = -1, n = 0;
  byte note_count[128]; // better be a private class var maybe
  int midi_note;
  int desiredFree = min(SACRIFY_VOICES, int(_maxVoices) - 1);
  float score;
  float maxKillScore = 0.0f;
  float maxSameKillScore = 0.0f;
  memset(note_count, 0, 128);
  for (int i = 0 ; i < MAX_POLYPHONY ; i++) {
    if (Voices[i].isActive() && !Voices[i].isDying() ) {
      n++;
      midi_note = Voices[i].getMidiNote();
      note_count[midi_note]++;
      if (!_sfzInstrument && note_count[midi_note] > _keyboard[midi_note].limit_same) {
        id = -1;
        for (int j = 0 ; j < MAX_POLYPHONY ; j++) {
          if (Voices[j].isActive() && !Voices[j].isDying() && Voices[j].getMidiNote() == midi_note) {
            score = Voices[j].getKillScore();
            if (id < 0 || score > maxSameKillScore) {
              maxSameKillScore = score;
              id = j;
            }
          }
        }
        if (id >= 0) {
          ++_stealsSameNote;
          Voices[id].end(Adsr::END_FAST);
        }
        //ESP_LOGI("","SAMPLER: KILL SAME NOTE id=%d", id);
        return;
      }
      score = Voices[i].getKillScore();
      if (id < 0 || score > maxKillScore) {
        maxKillScore = score;
        id = i;
      }
    }
  }
  if ( ( n + desiredFree ) > _maxVoices ) {
    if (id >= 0) {
      ++_stealsPolyphony;
      Voices[id].end(Adsr::END_FAST);
    }
    //ESP_LOGI("","SAMPLER: KILL EXTRA VOICE id=%d", id);
    return;
  }
}


inline void SamplerEngine::setPitch(int number) {
  _pitchBend=number;
  float speedModifier = ((((float)number + 8191.5f) * (float)TWO_DIV_16383 ) - 1.0f ) * (float)_pitchBendSemitones;
  speedModifier = fast_semitones2speed(speedModifier);
  for (int i=0; i<_allocatedVoices; i++) {
    Voices[i].setPitch(speedModifier);
  }
}

void SamplerEngine::setMaxVoices(byte value) {
  const uint8_t cap = constrain(value, 1, _allocatedVoices);
  _adaptivePolyphony.reset(cap, getUnderruns(), _cpuPressure.load(), millis());
  _maxVoices = cap;
}

void SamplerEngine::updateAdaptivePolyphony() {
  if (_adaptivePolyphony.update(getUnderruns(), _cpuPressure.load(), millis()))
    _maxVoices = _adaptivePolyphony.limit();
}

void SamplerEngine::allNotesOff(bool immediate) {
  if(_sfzInstrument) _sfzControls.resetKeys();
  for (int i = 0; i < _allocatedVoices; ++i) {
    Voices[i].setPressed(false);
    Voices[i].end(immediate ? Adsr::END_NOW : Adsr::END_REGULAR);
  }
}

void SamplerEngine::printStreamStats() {
  samplerMemoryReport("idle");
  if(_sfzInstrument && _sfzParameterCount) {
    const auto& p=_sfzParameters[0];
    ESP_LOGI("SFZ_ENV","param0 attack_ms=%.3f decay_ms=%.3f sustain=%.3f release_ms=%.3f effective_release_ms=%.3f cc72=%u cc73=%u same_note_cap=%u",
      p.attack*1000.0f,p.decay*1000.0f,p.sustainLevel,p.release*1000.0f,
      sfz::releaseTime(p,_sfzControls)*1000.0f,unsigned(_sfzControls.cc72),unsigned(_sfzControls.get(73)),unsigned(SFZ_MAX_SAME_NOTES));
  }
  uint32_t cacheBytes=0,extentBytes=0;
  for(unsigned i=0;i<_allocatedVoices;++i) cacheBytes+=Voices[i].loopCacheBytes();
  for(const auto& source:_sampleSources) extentBytes+=uint32_t(source.sectors.capacity()*sizeof(chain_t));
  ESP_LOGI("MEM","map=%u internal, voice_pcm=%u internal, loop_prefix=%lu PSRAM, sources=%u/%u bytes in %s, extents=%lu bytes, params=%u internal, candidates=%u PSRAM",
      unsigned(sizeof(_sampleMap)),unsigned(_allocatedVoices*2*(VOICE_BUFFER_FRAMES+1)*sizeof(PcmFrame)),
      (unsigned long)cacheBytes,unsigned(_sampleSources.size()*sizeof(sample_source_t)),
      unsigned(_sampleSources.capacity()*sizeof(sample_source_t)),samplerMemoryRegion(_sampleSources.data()),
      (unsigned long)extentBytes,unsigned(_sfzParameterCount*sizeof(sfz::Parameters)),
      unsigned(_sfzCandidateCount*sizeof(sfz::Candidate<sample_t>)));
  if (_sfzCandidates) ESP_LOGI("SFZ","candidates=%u max_select_us=%lu layer_overflows=%lu cc64=%u",
      unsigned(_sfzCandidateCount),(unsigned long)_sfzMaxSelectUs,
      (unsigned long)_sfzLayerOverflows,unsigned(_sfzCC64));
  uint32_t underruns = 0, slowest = 0;
  for (int i = 0; i < _allocatedVoices; ++i) {
    underruns += Voices[i].underruns();
    slowest = max(slowest, Voices[i].maxFeedMicros());
  }
  ESP_LOGI("STREAM", "underruns=%lu max_refill_us=%lu", (unsigned long)underruns, (unsigned long)slowest);
  ESP_LOGI("STREAM", "voices=%d limit=%u/%u allocated=%u cpu_pressure=%lu steal_limit=%lu steal_same=%lu steal_immediate=%lu",
           getActiveVoices(), unsigned(_maxVoices), unsigned(_adaptivePolyphony.cap()), unsigned(_allocatedVoices),
           (unsigned long)_cpuPressure.load(),
           (unsigned long)_stealsPolyphony, (unsigned long)_stealsSameNote,
           (unsigned long)_stealsImmediate);
#if DEBUG_AUDIO_DIAGNOSTICS
  printAudioDiagnostics();
#endif
}

bool SamplerEngine::needsRefill() {
  for (int i = 0; i < _allocatedVoices; ++i)
    if (Voices[i].hunger()) return true;
  return false;
}

uint32_t SamplerEngine::getUnderruns() const {
  uint32_t count = 0;
  for (int i = 0; i < _allocatedVoices; ++i) count += Voices[i].underruns();
  return count;
}

uint32_t SamplerEngine::getReadErrors() const {
#if DEBUG_AUDIO_DIAGNOSTICS
  return audio_debug::control.count(audio_debug::READ_ERROR);
#else
  return 0;
#endif
}
