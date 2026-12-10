// Conditional region selection and voice lifecycle are exclusively Core1 work.
#include "sfz_voice_allocation.h"

uint32_t SamplerEngine::trimSfzNoteVoices(uint8_t note,unsigned incoming) {
  const uint32_t victims=sfz::sameNoteVictims(Voices,_allocatedVoices,note,SFZ_MAX_SAME_NOTES,incoming);
  for(unsigned i=0;i<_allocatedVoices;++i) if(victims&(1u<<i)) {
    Voices[i].end(Adsr::END_NOW); // a strict slot cap cannot retain an extra fading voice
    ++_stealsSameNote;
  }
  return victims;
}

void SamplerEngine::startSfzVoice(unsigned slot, const sample_t& mapping, uint8_t note, uint8_t velocity,uint16_t candidate) {
  if (mapping.source >= _sampleSources.size() || mapping.params >= _sfzParameterCount) return;
  const sfz::Parameters& p=_sfzParameters[mapping.params];
  if(candidate==UINT16_MAX) {
    const uint32_t victims=trimSfzNoteVoices(note,1);
    // Reuse a reclaimed same-key slot before stealing an unrelated note.
    for(unsigned i=0;i<_maxVoices;++i) if(victims&(1u<<i)) { slot=i;break; }
  }
  if(p.notePolyphonyOne && candidate==UINT16_MAX) for(unsigned i=0;i<_allocatedVoices;++i) {
    if(Voices[i].isActive() && !Voices[i].isDying() && Voices[i].getMidiNote()==note &&
        Voices[i].getMidiVelo()<=velocity && _sfzVoiceParams[i]<_sfzParameterCount) {
      Voices[i].setReleaseDuration(_sfzParameters[_sfzVoiceParams[i]].offTime);
      Voices[i].end(Adsr::END_REGULAR,true);
    }
  }
  if (Voices[slot].isActive()) ++_stealsImmediate;
  Voices[slot].end(Adsr::END_NOW);
  Voices[slot].setAttackTime(p.attack); Voices[slot].setDecayTime(p.decay);
  Voices[slot].setReleaseDuration(sfz::releaseTime(p,_sfzControls)); Voices[slot].setSustainLevel(p.sustainLevel);
  const float track=fminf(100.0f,fmaxf(0.0f,p.velocityTrack+p.velocityCC99*sfz::unit(_sfzControls.cc99)));
  const float gain=track==0.0f ? 1.0f : powf(float(velocity)*(1.0f/127.0f),track*0.02f);
  float left,right; sfz::stereoGain(p,_sfzControls,left,right);
  float onset=1.0f;
  if(candidate!=UINT16_MAX) {
    const auto& s=_sfzCandidates[candidate].selection;
    onset=sfz::staticFade(s,note,velocity);
    const float fade=sfz::controllerFade(s,_sfzControls); left*=fade; right*=fade;
  }
  Voices[slot].start(_sampleSources[mapping.source],mapping,note,velocity,p.offset,gain*onset,p.oneShot,left,right,p.end);
  _sfzVoiceParams[slot]=mapping.params;
  _sfzVoiceCandidate[slot]=candidate;
  _sfzVoiceGroup[slot]=candidate==UINT16_MAX?0:_sfzCandidates[candidate].selection.group;
}

bool SamplerEngine::handleSfzCC(uint8_t number,uint8_t value) {
  if(!_sfzInstrument) return false;
  // The explicitly reduced profile owns these optional-sound CCs so they
  // cannot accidentally change the sampler's unrelated effect parameters.
  const uint8_t flag=number==7?1:number==10?2:number==99?4:number==72?8:0;
  _sfzControls.set(number,value);
  const bool owned=(flag && (_sfzControls.owned&flag)) || _sfzControls.owns(number) ||
      (_sfzControls.reduced && number>=20 && number<=24);
  if(!owned) {
    // Generic INI sound-controller knobs rewrite the entire parameter table.
    // An SFZ controller needs an explicit modulation; an unmapped CC73 must
    // not replace a piano's authored 1ms attack (CC64 still reaches sustain).
    return number==72 || number==73 || number==75 || number==76;
  }
  for(unsigned i=0;i<_allocatedVoices;++i) {
    if(!Voices[i].isActive() || _sfzVoiceParams[i]>=_sfzParameterCount) continue;
    const auto& p=_sfzParameters[_sfzVoiceParams[i]];
    if((p.controllers&flag) && flag==8) {
      if(!Voices[i].isDying()) Voices[i].setReleaseDuration(sfz::releaseTime(p,_sfzControls));
    }
    const uint16_t id=_sfzVoiceCandidate[i];
    const bool fades=id<_sfzCandidateCount && sfz::fadesOnCC(_sfzCandidates[id].selection,number);
    if(fades || ((flag==1 || flag==2) && (p.controllers&flag))) {
      float left,right; sfz::stereoGain(p,_sfzControls,left,right);
      if(id<_sfzCandidateCount) { const float fade=sfz::controllerFade(_sfzCandidates[id].selection,_sfzControls);left*=fade;right*=fade; }
      Voices[i].setStereoGain(left,right);
    }
  }
  return number!=64; // CC64 also reaches the ordinary sustain handler
}

void SamplerEngine::noteOnSfz(uint8_t note, uint8_t velocity) {
  const uint32_t began=micros();
  const float random=sfz::randomUnit(_sfzRandom);
  _sfzControls.set(64,_sfzCC64);
  uint16_t selected[sfz::maxLayers]{};
  unsigned count=0;
  for (unsigned i=_sfzKeyOffsets[note];i<_sfzKeyOffsets[note+1];++i) {
    auto& candidate=_sfzCandidates[i];
    const bool match=sfz::matchesSelection(candidate.selection,velocity,_sfzControls,random) &&
        sfz::staticFade(candidate.selection,note,velocity)>0.0f;
    if (match && candidate.mapping.source < _sampleSources.size() &&
        candidate.mapping.params < _sfzParameterCount) {
      if (count < sfz::maxLayers) selected[count]=uint16_t(i);
      ++count;
    }
  }
  _sfzMaxSelectUs=max(_sfzMaxSelectUs,uint32_t(micros()-began));
  if (count > sfz::maxLayers || count > _maxVoices || count > SFZ_MAX_SAME_NOTES) { ++_sfzLayerOverflows; return; }
  if(!count) return;
  trimSfzNoteVoices(note,count);
  // Choke only voices from earlier events, before starting this hit's layers.
  for (unsigned slot=0;slot<_allocatedVoices;++slot) {
    if (!Voices[slot].isActive()) continue;
    for (unsigned layer=0;layer<count;++layer) {
      const auto& s=_sfzCandidates[selected[layer]].selection;
      const auto& mapping=_sfzCandidates[selected[layer]].mapping;
      if(_sfzParameters[mapping.params].notePolyphonyOne && !Voices[slot].isDying() &&
          Voices[slot].getMidiNote()==note && Voices[slot].getMidiVelo()<=velocity &&
          _sfzVoiceGroup[slot]==s.group && _sfzVoiceParams[slot]<_sfzParameterCount) {
        Voices[slot].setReleaseDuration(_sfzParameters[_sfzVoiceParams[slot]].offTime);
        Voices[slot].end(Adsr::END_REGULAR,true); break;
      }
      if (s.group && _sfzVoiceOffBy[slot] && s.group==_sfzVoiceOffBy[slot]) {
        Voices[slot].end(_sfzVoiceNormalOff[slot] ? Adsr::END_REGULAR : Adsr::END_FAST,true);
        break;
      }
    }
  }
  uint32_t reserved=0;
  for (unsigned layer=0;layer<count;++layer) {
    int slot=-1;
    float best=-1.0f;
    for (unsigned i=0;i<_maxVoices;++i) {
      if (reserved & (1u<<i)) continue;
      if (!Voices[i].isActive()) { slot=int(i); break; }
      const float score=Voices[i].getKillScore();
      if (score>best) { best=score; slot=int(i); }
    }
    if (slot<0) { ++_sfzLayerOverflows; break; }
    reserved |= 1u<<unsigned(slot);
    const auto& c=_sfzCandidates[selected[layer]];
    startSfzVoice(unsigned(slot),c.mapping,note,velocity,selected[layer]);
    _sfzVoiceOffBy[slot]=c.selection.offBy;
    _sfzVoiceNormalOff[slot]=c.selection.normalOff;
    fillBuffer(); // service streaming before admitting another selected layer
  }
}
