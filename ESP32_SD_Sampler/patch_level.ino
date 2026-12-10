#include <Preferences.h>
#include "patch_level.h"

patch_level::Audio PatchAudio;
namespace {
patch_level::Identity levelIdentity;
bool levelValid=false,levelDirty=false,levelFailed=false,levelWorking=false;
bool levelCaptured=false;
int levelSteps=0;
uint32_t levelChanged=0,levelRevision=0;
const char* levelMessage="Default";
enum LevelPhase { LEVEL_IDLE,LEVEL_PRIME,LEVEL_MEASURE,LEVEL_FREEZE,LEVEL_CLEANUP };
LevelPhase levelPhase=LEVEL_IDLE;
sfz::Document levelOriginal,levelReference;
uint8_t levelSustain=0,levelKeys[128]{};
uint8_t levelPreviousVoiceLimit=0;
int levelPitch=0;
unsigned levelKeyCount=0,levelNotes=0,levelIssued=0,levelChord=0;
uint32_t levelBegan=0,levelUnderruns=0,levelPressure=0;
uint32_t levelMeasureTicket=0;
uint32_t levelHoldTicket=0,levelAckBegan=0,levelReadErrors=0;
bool levelAckSeen=false,levelPanic=false;
const char* levelError=nullptr;
float levelPeak=0;

bool levelWait(patch_level::Mode mode) {
  const uint32_t ticket=PatchAudio.request(mode);
  if(!PatchAudio.running.load(std::memory_order_acquire)) return true; // setup, audio task asleep
  const uint32_t began=millis();
  while(PatchAudio.ack.load(std::memory_order_acquire)!=ticket) {
    if(millis()-began>200) return false;
    if(mode==patch_level::Fade) Sampler.fillBuffer();
    vTaskDelay(1);
  }
  // Drain previously queued I2S blocks before flash stalls either CPU.
  vTaskDelay(pdMS_TO_TICKS(20));
  return true;
}
bool levelWrite(int steps) {
  // Caller owns a fully muted/acknowledged audio window. Never during playback.
  Preferences prefs;
  if(!levelValid || !prefs.begin("patch-level",false)) return false;
  uint8_t bytes[patch_level::recordSize],verify[patch_level::recordSize];
  bool good=true;
  if(prefs.isKey(levelIdentity.key)) {
    int previous;
    good=prefs.getBytesLength(levelIdentity.key)==sizeof(bytes) &&
      prefs.getBytes(levelIdentity.key,bytes,sizeof(bytes))==sizeof(bytes) &&
      patch_level::decode(levelIdentity,bytes,previous);
  }
  if(good) {
    patch_level::encode(levelIdentity,steps,bytes);
    good=prefs.putBytes(levelIdentity.key,bytes,sizeof(bytes))==sizeof(bytes) &&
      prefs.getBytes(levelIdentity.key,verify,sizeof(verify))==sizeof(verify) &&
      !memcmp(bytes,verify,sizeof(bytes));
  }
  prefs.end();return good;
}
void levelSave() {
  if(!levelDirty) return;
  const bool good=levelWrite(levelSteps);
  levelDirty=!good;levelFailed=!good;levelMessage=good?"Saved":"Save failed";++levelRevision;
  ESP_LOGI("LEVEL","patch=%s gain_half_db=%d saved=%u",levelIdentity.path,levelSteps,unsigned(good));
}
void levelFinish(const char* error) {
  if(levelPhase==LEVEL_CLEANUP) {
    if(error) { levelError=error;levelMessage=error;++levelRevision; }
    return; // retain the pending mute ticket; repeated Back cannot restart it
  }
  levelError=error;levelPhase=LEVEL_CLEANUP;levelBegan=millis();levelAckSeen=false;
  levelHoldTicket=PatchAudio.request(patch_level::Hold);
  levelMessage=error?error:"Saving (muted)";++levelRevision;
}
void levelComplete() {
  const char* error=levelError;
  if(levelCaptured) Sampler.calibrationRestore(levelOriginal,levelSustain,levelPitch);
  else Sampler.allNotesOff(true);
  if(levelPanic) Sampler.setSustain(false);
  // Measurement bypasses FX. Clear pre-test tails while still muted.
  for(unsigned s=0;s<2;++s) Effects.setSlot(s,Effects.type(s),Effects.param(s,0),Effects.param(s,1));
  int result=0;
  if(!error && !patch_level::normalize(levelPeak,result)) error="No signal";
  if(!error && levelPeak*patch_level::gain(result)>0.501188f) error="Trim range too small";
  if(!error) {
    if(levelWrite(result)) {
      levelSteps=result;levelDirty=false;levelFailed=false;
      levelMessage=result==patch_level::maxSteps?"Saved / boost capped":"Normalized / saved";
      PatchAudio.target.store(patch_level::gain(result));
      ESP_LOGI("LEVEL","reference_peak=%f gain_half_db=%d notes=%u chords=3 target=-6dBFS",levelPeak,result,levelNotes);
    } else error="Save failed";
  }
  if(error) levelMessage=error;
  if(error) ESP_LOGW("LEVEL","calibration=%s chord=%u issued=%u/%u underruns=%lu reads=%lu cpu=%lu",
    error,levelChord+1,levelIssued,levelNotes,(unsigned long)(Sampler.getUnderruns()-levelUnderruns),
    (unsigned long)(Sampler.getReadErrors()-levelReadErrors),(unsigned long)(Sampler.getCpuPressure()-levelPressure));
  if(levelPreviousVoiceLimit) {
    Sampler.restoreCalibrationVoiceLimit(levelPreviousVoiceLimit);levelPreviousVoiceLimit=0;
  }
  levelPhase=LEVEL_IDLE;levelWorking=false;++levelRevision;
  levelCaptured=false;
  levelError=nullptr;levelPanic=false;
  PatchAudio.request(patch_level::Normal);
}
void levelPrime() {
  Sampler.calibrationRestore(levelReference,0,0);
  levelIssued=0;levelBegan=millis();levelPhase=LEVEL_PRIME;++levelRevision;
}
}

bool patchLevelBusy() { return levelWorking; }
bool patchLevelCanRefill() { return levelPhase!=LEVEL_FREEZE && levelPhase!=LEVEL_CLEANUP; }
unsigned patchLevelNoteCount() {
  const unsigned limit=unsigned(Sampler.getVoiceLimit());
  return limit>patch_level::calibrationNotes?patch_level::calibrationNotes:limit;
}
int patchLevelSteps() { return levelSteps; }
const char* patchLevelStatus() { return levelMessage; }
uint32_t patchLevelRevision() { return levelRevision; }
unsigned patchLevelProgress() {
  if(levelPhase==LEVEL_IDLE || levelPhase==LEVEL_CLEANUP) return 0;
  unsigned progress=levelChord*33;
  if(levelPhase==LEVEL_MEASURE) progress+=unsigned(PatchAudio.frames.load())*33/(SAMPLE_RATE*4);
  return progress>99?99:progress;
}
bool patchLevelBeforeLoad() {
  if(levelWorking) return false;
  if(!levelWait(patch_level::Fade)) { PatchAudio.request(patch_level::Normal);return false; }
  Sampler.allNotesOff(true);
  levelSave();
  // Storage failure must not trap the player in a patch. It remains unsaved.
  return true;
}
void patchLevelLoaded(const char* path) {
  levelIdentity=patch_level::Identity{};
  levelValid=levelIdentity.set(path);levelSteps=0;levelDirty=levelFailed=false;
  levelMessage=levelValid?"Default":"No patch";
  if(levelValid) {
    Preferences prefs;
    if(prefs.begin("patch-level",true)) {
      if(prefs.isKey(levelIdentity.key)) {
        uint8_t bytes[patch_level::recordSize];
        const bool good=prefs.getBytesLength(levelIdentity.key)==sizeof(bytes) &&
          prefs.getBytes(levelIdentity.key,bytes,sizeof(bytes))==sizeof(bytes) &&
          patch_level::decode(levelIdentity,bytes,levelSteps);
        levelMessage=good?"Saved":"Invalid saved level";
      }
      prefs.end();
    }
  }
  PatchAudio.target.store(patch_level::gain(levelSteps));
  // Hold snaps trim to this patch's target before the first audible block.
  if(levelWait(patch_level::Hold)) PatchAudio.request(patch_level::Normal);
  else levelMessage="Audio timeout";
  ++levelRevision;
}
void patchLevelAdjust(int direction) {
  if(!levelValid || levelWorking || !Sampler.isInstrumentReady()) return;
  const int value=patch_level::clampSteps(levelSteps+direction);
  if(value==levelSteps) return;
  levelSteps=value;levelDirty=true;levelFailed=false;levelChanged=millis();
  levelMessage="Pending: wait quiet";++levelRevision;
  PatchAudio.target.store(patch_level::gain(value));
}
bool patchLevelStart() {
  if(levelWorking || !levelValid || !Sampler.isInstrumentReady()) return false;
  levelWorking=true;
  levelPhase=LEVEL_IDLE;levelCaptured=levelPanic=false;levelError=nullptr;
  levelPreviousVoiceLimit=0;
  levelNotes=patchLevelNoteCount();levelChord=levelIssued=0;
  levelUnderruns=Sampler.getUnderruns();levelPressure=Sampler.getCpuPressure();levelReadErrors=Sampler.getReadErrors();
  if(!levelWait(patch_level::Fade)) {
    levelFinish("Audio timeout");return false;
  }
  if(!levelWait(patch_level::Hold)) {
    levelFinish("Audio timeout");return false;
  }
  Sampler.calibrationPrepare(levelOriginal,levelSustain,levelPitch);
  levelCaptured=true;
  // Derive a reusable reference without exposing private sampler state.
  uint8_t ignoredSustain;int ignoredPitch;
  Sampler.calibrationPrepare(levelReference,ignoredSustain,ignoredPitch);
  levelKeyCount=Sampler.calibrationKeys(levelKeys);
  if(!levelKeyCount) { levelFinish("No mapped keys");return false; }
  levelPreviousVoiceLimit=Sampler.beginCalibrationVoiceLimit(patch_level::calibrationNotes);
  levelChord=0;levelPeak=0;levelMessage="Measuring (muted)";
  levelUnderruns=Sampler.getUnderruns();levelPressure=Sampler.getCpuPressure();levelReadErrors=Sampler.getReadErrors();
  levelPrime();return true;
}
void patchLevelCancel(bool panic) { if(levelWorking) { levelPanic|=panic;levelFinish("Cancelled"); } }
bool levelHoldReady() {
  if(PatchAudio.ack.load(std::memory_order_acquire)!=levelHoldTicket) return false;
  if(!levelAckSeen) { levelAckSeen=true;levelAckBegan=millis(); }
  return millis()-levelAckBegan>=20; // queued I2S blocks are silent before flash/reset
}
const char* levelStreamFailure() {
  if(Sampler.getReadErrors()!=levelReadErrors) return "SD read error";
  if(Sampler.getUnderruns()!=levelUnderruns) return "Stream underrun";
  if(Sampler.getCpuPressure()!=levelPressure) return "CPU overload";
  return nullptr;
}
void patchLevelPoll() {
  if(!levelWorking) {
    if(levelDirty && !levelFailed && millis()-levelChanged>=1000 && Sampler.getActiveVoices()==0) {
      levelWorking=true;
      if(levelWait(patch_level::Fade)) levelSave();
      else { levelMessage="Audio timeout";levelFailed=true;++levelRevision; }
      levelWorking=false;PatchAudio.request(patch_level::Normal);
    }
    return;
  }
  if(levelPhase==LEVEL_CLEANUP) {
    if(levelHoldReady()) levelComplete();
    else if(millis()-levelBegan>1000 && strcmp(levelMessage,"Audio not responding")) {
      if(!levelError) levelError="Audio not responding";
      levelMessage="Audio not responding";++levelRevision;
    }
    return; // no SD reads, retries, or coefficient writes before mute acknowledgement
  }
  if(levelPhase==LEVEL_IDLE) {
    levelFinish("Audio timeout");
    return;
  }
  if(const char* failure=levelStreamFailure()) {
    levelFinish(failure);return;
  }
  if(levelPhase==LEVEL_PRIME) {
    if(millis()-levelBegan>4000) { levelFinish("Buffer timeout");return; }
    if(Sampler.needsRefill()) return;
    if(levelIssued<levelNotes) {
      const unsigned index=(levelIssued*levelKeyCount/levelNotes+levelChord*levelKeyCount/9)%levelKeyCount;
      Sampler.noteOn(levelKeys[index],127);++levelIssued;return;
    }
    levelBegan=millis();levelPhase=LEVEL_MEASURE;levelMeasureTicket=PatchAudio.request(patch_level::Measure);++levelRevision;
  } else if(levelPhase==LEVEL_MEASURE) {
    if(PatchAudio.ack.load(std::memory_order_acquire)!=levelMeasureTicket) {
      if(millis()-levelBegan>1000) levelFinish("Audio timeout");
      return;
    }
    if(PatchAudio.invalid.load()) { levelFinish("Invalid audio");return; }
    if(millis()-levelBegan>6000) { levelFinish("Audio timeout");return; }
    if(PatchAudio.frames.load(std::memory_order_acquire)<SAMPLE_RATE*4) return;
    levelPhase=LEVEL_FREEZE;levelBegan=millis();levelAckSeen=false;
    levelHoldTicket=PatchAudio.request(patch_level::Hold);
  } else if(levelPhase==LEVEL_FREEZE) {
    if(!levelHoldReady()) {
      if(millis()-levelBegan>1000) levelFinish("Audio timeout");
      return;
    }
    if(PatchAudio.invalid.load()) { levelFinish("Invalid audio");return; }
    const float peak=PatchAudio.measuredPeak();if(peak>levelPeak) levelPeak=peak;
    if(++levelChord<3) levelPrime();else levelFinish(nullptr);
  }
}
