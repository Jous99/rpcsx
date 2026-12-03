// Host audio for hosts without an audio backend yet.
//
// TODO(windows-port): play guest audio through WASAPI. Until then the guest
// sees an audio device that accepts no data, like the unused HDMI outputs.

#include "AudioDevice.hpp"
#include "orbis/KernelAllocator.hpp"

AudioDevice *createHostAudioDevice() { return orbis::knew<AudioDevice>(); }
