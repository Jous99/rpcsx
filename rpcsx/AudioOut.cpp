#include "AudioOut.hpp"
#include "rx/format.hpp"
#include "rx/mem.hpp"
#include "rx/watchdog.hpp"
#include <atomic>
#include "rpcsx/host/File.hpp"
#include <chrono>
#include <cstdio>
#include <mutex>
#include <orbis/evf.hpp>
#include <orbis/utils/Logs.hpp>
#include <thread>
#include <vector>

// Guest audio is played with libsox where the build has it. Without it the
// channels are drained at the playback rate and the audio is dropped.
// TODO(windows-port): play it through WASAPI.
#ifdef RPCSX_HAS_SOX
#include <sox.h>
#endif

AudioOut::AudioOut() {
#ifdef RPCSX_HAS_SOX
  if (sox_init() != SOX_SUCCESS) {
    ORBIS_LOG_FATAL("Failed to initialize sox");
    std::abort();
  }
#endif
}

AudioOut::~AudioOut() {
  exit = true;
  for (auto &thread : threads) {
    thread.join();
  }
#ifdef RPCSX_HAS_SOX
  sox_quit();
#endif
}

void AudioOut::start() {
  std::lock_guard lock(thrMtx);
  threads.emplace_back(
      [this, channelInfo = channelInfo] { channelEntry(channelInfo); });
}

void AudioOut::channelEntry(AudioOutChannelInfo info) {
  char control_shm_name[128];
  char audio_shm_name[128];

  std::format_to(
      control_shm_name, "{}",
      rx::getShmGuestPath(rx::format("shm_{}_C", info.idControl)).string());
  std::format_to(
      audio_shm_name, "{}",
      rx::getShmGuestPath(rx::format("shm_{}_{}_A", info.channel, info.port))
          .string());

  auto openShm = [](const char *path, std::int64_t &size) {
    int fd = rpcsx::host::openFile(
        path, rpcsx::host::kOpenReadWrite | rpcsx::host::kOpenCreate);
    if (fd == -1) {
      std::perror(path);
      std::abort();
    }

    size = rpcsx::host::fileSize(fd);
    if (size < 0) {
      std::perror(path);
      std::abort();
    }

    auto address = rpcsx::host::mapFile(
        nullptr, size, rx::mem::kProtRead | rx::mem::kProtWrite, true, fd, 0);
    if (address == nullptr) {
      std::perror(path);
      std::abort();
    }

    return std::pair{fd, static_cast<std::uint8_t *>(address)};
  };

  std::int64_t controlSize;
  std::int64_t bufferSize;
  auto [controlFd, controlPtr] = openShm(control_shm_name, controlSize);
  auto [bufferFd, audioBuffer] = openShm(audio_shm_name, bufferSize);
  auto bitPattern = 1u << info.port;

  auto portOffset = 32 + 0x94 * info.port * 4;

  auto *params = reinterpret_cast<AudioOutParams *>(controlPtr + portOffset);

  // samples length will be inited after some time, so we wait for it
  while (params->sampleLength == 0) {
  }

  ORBIS_LOG_NOTICE("AudioOut: params", params->port, params->control,
                   params->formatChannels, params->formatIsFloat,
                   params->formatIsStd, params->freq, params->sampleLength);

  unsigned inChannels = 2;
  unsigned inSamples = params->sampleLength;
  unsigned sampleRate = 48000; // probably there is no point to parse
                               // frequency, because it's always 48000
  if (params->formatChannels == 2 && !params->formatIsFloat) {
    inChannels = 1;
    ORBIS_LOG_NOTICE(
        "AudioOut: format is ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_MONO");
  } else if (params->formatChannels == 4 && !params->formatIsFloat) {
    inChannels = 2;
    ORBIS_LOG_NOTICE(
        "AudioOut: format is ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_STEREO");
  } else if (params->formatChannels == 16 && !params->formatIsFloat &&
             !params->formatIsStd) {
    inChannels = 8;
    ORBIS_LOG_NOTICE(
        "AudioOut: format is ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_8CH");
  } else if (params->formatChannels == 16 && !params->formatIsFloat &&
             params->formatIsStd) {
    inChannels = 8;
    ORBIS_LOG_NOTICE(
        "AudioOut: outputParam is ORBIS_AUDIO_OUT_PARAM_FORMAT_S16_8CH_STD");
  } else if (params->formatChannels == 4 && params->formatIsFloat) {
    inChannels = 1;
    ORBIS_LOG_NOTICE(
        "AudioOut: format is ORBIS_AUDIO_OUT_PARAM_FORMAT_FLOAT_MONO");
  } else if (params->formatChannels == 8 && params->formatIsFloat) {
    inChannels = 2;
    ORBIS_LOG_NOTICE(
        "AudioOut: format is ORBIS_AUDIO_OUT_PARAM_FORMAT_FLOAT_STEREO");
  } else if (params->formatChannels == 32 && params->formatIsFloat &&
             !params->formatIsStd) {
    inChannels = 8;
    ORBIS_LOG_NOTICE(
        "AudioOut: format is ORBIS_AUDIO_OUT_PARAM_FORMAT_FLOAT_8CH");
  } else if (params->formatChannels == 32 && params->formatIsFloat &&
             params->formatIsStd) {
    inChannels = 8;
    ORBIS_LOG_NOTICE("AudioOut: format is "
                     "ORBIS_AUDIO_OUT_PARAM_FORMAT_FLOAT_8CH_STD");
  } else {
    ORBIS_LOG_ERROR("AudioOut: unknown format type");
  }

#ifdef RPCSX_HAS_SOX
  sox_signalinfo_t out_si = {
      .rate = static_cast<sox_rate_t>(sampleRate),
      .channels = inChannels,
      .precision = SOX_SAMPLE_PRECISION,
  };

  // need to be locked because libsox doesn't like simultaneous opening of the
  // output
  std::unique_lock lock(soxMtx);
  sox_format_t *output =
      sox_open_write("default", &out_si, NULL, "alsa", nullptr, nullptr);
  soxMtx.unlock();

  if (!output) {
    std::abort();
  }

  std::vector<sox_sample_t> samples(inSamples * inChannels);

  std::size_t clips = 0;
  SOX_SAMPLE_LOCALS;
#else
  auto period = std::chrono::microseconds(std::uint64_t{inSamples} * 1'000'000 /
                                          sampleRate);
  auto nextPeriod = std::chrono::steady_clock::now();
#endif

  while (!exit.load(std::memory_order::relaxed)) {
    if (params->control == 0) {
      std::this_thread::sleep_for(std::chrono::microseconds(10));
      continue;
    }

#ifdef RPCSX_HAS_SOX
    if (!params->formatIsFloat) {
      auto data = reinterpret_cast<const std::int16_t *>(audioBuffer);
      for (std::size_t i = 0; i < samples.size(); i++) {
        samples[i] = SOX_SIGNED_16BIT_TO_SAMPLE(data[i], clips);
      }
    } else {
      auto data = reinterpret_cast<const float *>(audioBuffer);
      for (std::size_t i = 0; i < samples.size(); i++) {
        samples[i] = SOX_FLOAT_32BIT_TO_SAMPLE(data[i], clips);
      }
    }

    if (sox_write(output, samples.data(), samples.size()) != samples.size()) {
      ORBIS_LOG_ERROR("AudioOut: sox_write failed");
    }
#else
    // Hand the buffer back at the rate the hardware would consume it.
    nextPeriod += period;
    std::this_thread::sleep_until(nextPeriod);
#endif

    // set zero to freeing audiooutput
    params->control = 0;

    // skip sceAudioOutMix%x event
    info.evf->set(bitPattern);
  }

#ifdef RPCSX_HAS_SOX
  sox_close(output);
#endif

  rpcsx::host::unmapFile(audioBuffer, bufferSize);
  rpcsx::host::unmapFile(controlPtr, controlSize);

  rpcsx::host::closeFile(controlFd);
  rpcsx::host::closeFile(bufferFd);
}
