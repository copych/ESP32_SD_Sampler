#if SAMPLER_USB_HOST
static void pollUsbMidiHost() {
  static bool resetPitchAfterCalibration=false;
  SamplerUsbHost::service(!Sampler.needsRefill());
  if (SamplerUsbHost::takePanic()) {
    if(patchLevelBusy()) {
      patchLevelCancel(true);resetPitchAfterCalibration=true;
    } else {
      Sampler.setSustain(false);
      Sampler.allNotesOff(true);
      Sampler.setPitch(0);
    }
  }
  if(resetPitchAfterCalibration && !patchLevelBusy()) {
    Sampler.setPitch(0);resetPitchAfterCalibration=false;
  }
  // Four musical messages per control pass; urgent PCM refill before each.
  SamplerUsbHost::Message message;
  for (unsigned n=0; n<4 && SamplerUsbHost::next(message); ++n) {
    if(patchLevelCanRefill()) Sampler.fillBuffer();
    switch (message.type) {
      case SamplerUsbHost::MESSAGE_NOTE_ON: handleNoteOn(message.channel,message.a,message.b); break;
      case SamplerUsbHost::MESSAGE_NOTE_OFF: handleNoteOff(message.channel,message.a,message.b); break;
      case SamplerUsbHost::MESSAGE_CC: handleCC(message.channel,message.a,message.b); break;
      case SamplerUsbHost::MESSAGE_PITCH_BEND: handlePitchBend(message.channel,SamplerUsbHost::pitchBend(message)); break;
      case SamplerUsbHost::MESSAGE_PROGRAM: handleProgramChange(message.channel,message.a); break;
      default: break;
    }
  }
}
#endif
