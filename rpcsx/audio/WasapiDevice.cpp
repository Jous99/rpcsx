// Host audio on Windows: plays guest audio through WASAPI shared mode.
//
// The guest device only holds the fragments orbis_audiod asked for (two
// periods of 256 frames), so its writes block one period at a time. audiod
// times its mixing by that and resets the output when two ticks come less
// than 1.66 ms apart; the guest's sounds then never finish. write() therefore
// paces by a clock running at the sample rate, and WASAPI's larger buffer
// only absorbs the host's scheduling jitter. Without a usable host device the
// samples are dropped at the same pace.

#include "AudioDevice.hpp"
#include "orbis/KernelAllocator.hpp"
#include "orbis/utils/Logs.hpp"

#include <windows.h>

#include <audioclient.h>
#include <chrono>
#include <cstring>
#include <mmdeviceapi.h>
#include <thread>

namespace {
constexpr REFERENCE_TIME kBufferDuration = 100 * 10000; // 100 ms

class WasapiDevice : public AudioDevice {
  IAudioClient *mClient = nullptr;
  IAudioRenderClient *mRender = nullptr;
  UINT32 mBufferFrames = 0;
  unsigned mFrameBytes = 0;
  // Time at which everything written so far has been played.
  std::chrono::steady_clock::time_point mPlayedAt{};
  // The device lives in memory shared by every guest process, but its COM
  // objects belong to the host process that opened them.
  DWORD mOwnerProcess = 0;

  void forgetOtherProcess() {
    if (mOwnerProcess != GetCurrentProcessId()) {
      mClient = nullptr;
      mRender = nullptr;
      mWorking = false;
      mOwnerProcess = GetCurrentProcessId();
    }
  }

  unsigned sampleBits() const {
    return mFormat == AudioFormat::S32_LE ? 32 : 16;
  }

  bool open() {
    if (FAILED(CoInitializeEx(nullptr, COINIT_MULTITHREADED))) {
      // Already initialized with another model on this thread: still usable.
    }

    IMMDeviceEnumerator *enumerator = nullptr;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr,
                                CLSCTX_ALL, __uuidof(IMMDeviceEnumerator),
                                reinterpret_cast<void **>(&enumerator)))) {
      return false;
    }

    IMMDevice *device = nullptr;
    auto hr = enumerator->GetDefaultAudioEndpoint(eRender, eConsole, &device);
    enumerator->Release();
    if (FAILED(hr)) {
      return false;
    }

    hr = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                          reinterpret_cast<void **>(&mClient));
    device->Release();
    if (FAILED(hr)) {
      return false;
    }

    WAVEFORMATEXTENSIBLE format{};
    format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    format.Format.nChannels = mChannels;
    format.Format.nSamplesPerSec = mFrequency;
    format.Format.wBitsPerSample = static_cast<WORD>(sampleBits());
    format.Format.nBlockAlign =
        static_cast<WORD>(mChannels * format.Format.wBitsPerSample / 8);
    format.Format.nAvgBytesPerSec =
        format.Format.nSamplesPerSec * format.Format.nBlockAlign;
    format.Format.cbSize = sizeof(format) - sizeof(WAVEFORMATEX);
    format.Samples.wValidBitsPerSample = format.Format.wBitsPerSample;
    format.SubFormat = KSDATAFORMAT_SUBTYPE_PCM;
    switch (mChannels) {
    case 1:
      format.dwChannelMask = SPEAKER_FRONT_CENTER;
      break;
    case 2:
      format.dwChannelMask = KSAUDIO_SPEAKER_STEREO;
      break;
    case 6:
      format.dwChannelMask = KSAUDIO_SPEAKER_5POINT1;
      break;
    case 8:
      format.dwChannelMask = KSAUDIO_SPEAKER_7POINT1_SURROUND;
      break;
    default:
      format.dwChannelMask = 0;
      break;
    }

    // Windows converts rate, format and channel layout to the mix format.
    hr = mClient->Initialize(AUDCLNT_SHAREMODE_SHARED,
                             AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                 AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                             kBufferDuration, 0, &format.Format, nullptr);
    if (FAILED(hr) || FAILED(mClient->GetBufferSize(&mBufferFrames)) ||
        FAILED(mClient->GetService(__uuidof(IAudioRenderClient),
                                   reinterpret_cast<void **>(&mRender))) ||
        FAILED(mClient->Start())) {
      ORBIS_LOG_ERROR("WASAPI: cannot open the audio output",
                      static_cast<std::uint32_t>(hr), mChannels, mFrequency);
      close();
      return false;
    }
    prefill();
    return true;
  }

  // Queues 30 ms of silence: the cushion that host scheduling jitter eats
  // into, since write() only stays a few milliseconds ahead.
  void prefill() {
    BYTE *target = nullptr;
    UINT32 frames = std::min<UINT32>(mFrequency * 3 / 100, mBufferFrames);
    if (mRender != nullptr && SUCCEEDED(mRender->GetBuffer(frames, &target))) {
      mRender->ReleaseBuffer(frames, AUDCLNT_BUFFERFLAGS_SILENT);
    }
  }

  void close() {
    if (mRender != nullptr) {
      mRender->Release();
      mRender = nullptr;
    }
    if (mClient != nullptr) {
      mClient->Stop();
      mClient->Release();
      mClient = nullptr;
    }
  }

  std::chrono::nanoseconds duration(std::uint64_t frames) const {
    return std::chrono::nanoseconds(mFrequency ? frames * 1000000000ull / mFrequency
                                               : 0);
  }

  // Frames the guest device can hold: its fragment count times its size.
  std::uint64_t guestBufferFrames() const {
    auto periodFrames = mFrameBytes ? mSampleSize / mFrameBytes : 0;
    return std::max<std::uint64_t>(periodFrames * std::max<unsigned>(mSampleCount, 2),
                                   256);
  }

  // Waits until `frames` more fit in the guest device, then counts them.
  void pace(std::uint64_t frames) {
    auto now = std::chrono::steady_clock::now();
    // A late write is caught up by the next ones; only a long stall (the
    // guest stopped writing) restarts the clock, else output would fall
    // behind real time.
    if (mPlayedAt + std::chrono::milliseconds(100) < now) {
      mPlayedAt = now;
    }
    std::this_thread::sleep_until(mPlayedAt + duration(frames) -
                                  duration(guestBufferFrames()));
    mPlayedAt += duration(frames);
  }

  std::uint64_t queuedFrames() const {
    auto now = std::chrono::steady_clock::now();
    if (mPlayedAt <= now || mFrequency == 0) {
      return 0;
    }
    return std::chrono::duration_cast<std::chrono::nanoseconds>(mPlayedAt - now)
               .count() *
           mFrequency / 1000000000ull;
  }

public:
  ~WasapiDevice() override {
    forgetOtherProcess();
    close();
  }

  void start() override {
    forgetOtherProcess();
    if (mWorking) {
      return;
    }
    if (mChannels == 0) {
      mChannels = 2;
    }
    if (mFrequency == 0) {
      mFrequency = 48000;
    }
    mFrameBytes = mChannels * sampleBits() / 8;
    if (mFormat != AudioFormat::AC3) {
      open();
    }
    mWorking = true;
  }

  void stop() override {
    forgetOtherProcess();
    close();
    mWorking = false;
  }

  // Drops what is queued and keeps the stream open, as ALSA's drop+prepare
  // does: orbis_audiod resets the device whenever it falls behind, and
  // reopening it each time made it fall behind again.
  void reset() override {
    forgetOtherProcess();
    if (mClient != nullptr) {
      mClient->Stop();
      mClient->Reset();
      prefill();
      mClient->Start();
    }
    mPlayedAt = {};
  }

  long write(void *buf, long len) override {
    forgetOtherProcess();
    if (!mWorking) {
      start();
    }
    auto frames = static_cast<UINT32>(len / mFrameBytes);
    pace(frames);
    if (mRender == nullptr) {
      return len;
    }

    auto data = static_cast<const std::byte *>(buf);
    UINT32 written = 0;
    while (written < frames) {
      UINT32 padding = 0;
      if (FAILED(mClient->GetCurrentPadding(&padding))) {
        close();
        return len;
      }
      auto count = std::min(mBufferFrames - padding, frames - written);
      if (count == 0) {
        // The host fell behind the clock: drop the rest instead of
        // stalling audiod.
        break;
      }
      BYTE *target = nullptr;
      if (FAILED(mRender->GetBuffer(count, &target))) {
        close();
        return len;
      }
      std::memcpy(target, data + written * mFrameBytes, count * mFrameBytes);
      mRender->ReleaseBuffer(count, 0);
      written += count;
    }
    return len;
  }

  audio_buf_info getOSpace() override {
    forgetOtherProcess();
    // Same shape as AlsaDevice::getOSpace(), which orbis_audiod is used to.
    auto periodFrames = mFrameBytes ? mSampleSize / mFrameBytes : 0;
    auto capacity = guestBufferFrames();
    auto freeFrames = capacity - std::min(capacity, queuedFrames());
    // Room frees up a whole period at a time, as with a DMA engine: reporting
    // a few frames made orbis_audiod write a few frames per call and mix
    // its clients' ports only a couple of times per second.
    auto fragments = periodFrames ? freeFrames / periodFrames : 0;
    return {
        .fragments = static_cast<orbis::sint>(fragments),
        .fragsize = static_cast<orbis::sint>(mSampleCount),
        .fragstotal = static_cast<orbis::sint>(mSampleSize),
        .bytes = static_cast<orbis::sint>(fragments * mSampleSize),
    };
  }
};
} // namespace

AudioDevice *createHostAudioDevice() { return orbis::knew<WasapiDevice>(); }
