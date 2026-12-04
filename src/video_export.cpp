// Video export, the copy of the game that makes the video (--gw2_export_video=<replay file> --gw2_export_out=<file>):
// it plays the replay as soon as the menus are up, as the benchmark does, and writes it to an .mp4. The copy the player
// uses starts it and follows its progress (video_export_job.cpp).
//
// The picture: on every new tick of the replay the game thread asks for a frame, and a thread of its own copies the
// presenter's latest guest output back from the graphics card (CaptureGuestOutput: the game's own picture, before
// the presenter draws any of our overlays over it) and hands it to the encoder. A frame's time is its tick, at 60
// a second, so a frame copied late still lands where it belongs. The encoder is opened on a frame of the menus before
// the replay starts, so its start-up costs no frames of the run.
//
// The sound: the game hands its mixer's output to the kernel 256 samples at a time (sub_82144878 below), whether or not
// the speakers are muted. Each block is folded to stereo the way the speakers get it. The mixer keeps the clock's time
// and the replay keeps its own ticks, which drift apart when the game is held up for a moment; each block is therefore
// placed by the tick it arrived on, and when the sound has run more than a few milliseconds ahead of the picture a
// block is left out, or when behind, a moment of silence goes in. Over a long run the two stay together.
//
// The encoders are Windows' own (Media Foundation's sink writer: H.264 and AAC in an .mp4), so nothing is shipped
// for them.

#include "video_export.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include <rex/audio/conversion.h>
#include <rex/audio/downmix.h>
#include <rex/cvar.h>
#include <rex/hook.h>
#include <rex/logging.h>
#include <rex/ui/presenter.h>

#if defined(_WIN32)
#include <windows.h>
#include <mfapi.h>
#include <mferror.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <wrl/client.h>
#include <codecapi.h>
#endif

#include "demo.h"
#include "updater/update_paths.h"
#include "guest_memory.h"

REXCVAR_DEFINE_STRING(gw2_export_video, "", "Geometry Wars",
                      "A replay file to play as soon as the menus are up, writing it to a video (gw2_export_out)");
REXCVAR_DEFINE_STRING(gw2_export_out, "", "Geometry Wars", "Where gw2_export_video writes its .mp4");
REXCVAR_DEFINE_STRING(gw2_export_progress, "", "Geometry Wars",
                      "A file gw2_export_video keeps its progress in, for the copy of the game that started it");
REXCVAR_DEFINE_INT32(gw2_export_seconds, 0, "Geometry Wars", "Stop the video after this many seconds (0: the whole replay)");
REXCVAR_DEFINE_BOOL(gw2_export_hidden, false, "Geometry Wars", "Keep the window out of sight while exporting");

namespace gw2::video_export {
namespace {

constexpr uint32_t kStartState = 0x821993F0;  // 0 or 3 in the menus (demo.cpp)
constexpr uint32_t kTicksPerSecond = 60;
constexpr uint32_t kSampleRate = 48000;
constexpr uint32_t kSamplesPerTick = kSampleRate / kTicksPerSecond;
constexpr uint32_t kBlockSamples = 256;  // a mixer block, per channel
// 720p at 60: plenty for the game's fine lines and sparks, and small enough to share (about 90 MB a minute).
constexpr uint32_t kBitsPerPixelSecond = 13;  // 12 Mbit/s at 1280x720, scaled for other sizes
constexpr uint32_t kAudioBytesPerSecond = 24000;  // 192 kbit/s AAC
constexpr size_t kMaxWaitingFrames = 8;            // asked for but not yet copied
constexpr int64_t kHundredNsPerSecond = 10'000'000;
// How far the sound may run from the picture before a block is left out or silence goes in: 2.5 ticks.
constexpr int64_t kMaxDriftSamples = kSamplesPerTick * 5 / 2;

enum class Phase { kWaiting, kOpening, kRequested, kRecording, kFinishing };

#if defined(_WIN32)
using Microsoft::WRL::ComPtr;

// An .mp4 with one H.264 video stream and one AAC stereo stream. Not thread-safe: the capture thread owns it.
class Mp4Writer {
 public:
  ~Mp4Writer() { Close(); }

  bool Open(const std::filesystem::path& path, uint32_t width, uint32_t height) {
    if (FAILED(MFStartup(MF_VERSION, MFSTARTUP_LITE))) return Fail("MFStartup");
    started_ = true;
    width_ = width;
    height_ = height;
    const uint32_t bitrate =
        uint32_t(std::min<uint64_t>(uint64_t(width) * height * kBitsPerPixelSecond, 40'000'000));

    ComPtr<IMFAttributes> attributes;
    MFCreateAttributes(&attributes, 2);
    attributes->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    attributes->SetGUID(MF_TRANSCODE_CONTAINERTYPE, MFTranscodeContainerType_MPEG4);
    if (FAILED(MFCreateSinkWriterFromURL(path.wstring().c_str(), nullptr, attributes.Get(), &writer_))) {
      return Fail("MFCreateSinkWriterFromURL");
    }

    ComPtr<IMFMediaType> video_out;
    MFCreateMediaType(&video_out);
    video_out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    video_out->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);
    video_out->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
    video_out->SetUINT32(MF_MT_MPEG2_PROFILE, eAVEncH264VProfile_High);
    video_out->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(video_out.Get(), MF_MT_FRAME_SIZE, width, height);
    MFSetAttributeRatio(video_out.Get(), MF_MT_FRAME_RATE, kTicksPerSecond, 1);
    MFSetAttributeRatio(video_out.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (FAILED(writer_->AddStream(video_out.Get(), &video_stream_))) return Fail("AddStream (video)");

    ComPtr<IMFMediaType> video_in;
    MFCreateMediaType(&video_in);
    video_in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    video_in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32);
    video_in->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    video_in->SetUINT32(MF_MT_DEFAULT_STRIDE, width * 4);  // top row first
    MFSetAttributeSize(video_in.Get(), MF_MT_FRAME_SIZE, width, height);
    MFSetAttributeRatio(video_in.Get(), MF_MT_FRAME_RATE, kTicksPerSecond, 1);
    MFSetAttributeRatio(video_in.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    // The bitrate as a ceiling the encoder keeps to (some hardware encoders ignore the stream's average otherwise).
    ComPtr<IMFAttributes> encoding;
    MFCreateAttributes(&encoding, 3);
    encoding->SetUINT32(CODECAPI_AVEncCommonRateControlMode, eAVEncCommonRateControlMode_PeakConstrainedVBR);
    encoding->SetUINT32(CODECAPI_AVEncCommonMeanBitRate, bitrate);
    encoding->SetUINT32(CODECAPI_AVEncCommonMaxBitRate, bitrate * 3 / 2);
    if (FAILED(writer_->SetInputMediaType(video_stream_, video_in.Get(), encoding.Get()))) {
      return Fail("SetInputMediaType (video)");
    }

    ComPtr<IMFMediaType> audio_out;
    MFCreateMediaType(&audio_out);
    audio_out->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    audio_out->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_AAC);
    audio_out->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    audio_out->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kSampleRate);
    audio_out->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    audio_out->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kAudioBytesPerSecond);
    if (FAILED(writer_->AddStream(audio_out.Get(), &audio_stream_))) return Fail("AddStream (audio)");

    ComPtr<IMFMediaType> audio_in;
    MFCreateMediaType(&audio_in);
    audio_in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
    audio_in->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM);
    audio_in->SetUINT32(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);
    audio_in->SetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, kSampleRate);
    audio_in->SetUINT32(MF_MT_AUDIO_NUM_CHANNELS, 2);
    audio_in->SetUINT32(MF_MT_AUDIO_BLOCK_ALIGNMENT, 4);
    audio_in->SetUINT32(MF_MT_AUDIO_AVG_BYTES_PER_SECOND, kSampleRate * 4);
    if (FAILED(writer_->SetInputMediaType(audio_stream_, audio_in.Get(), nullptr))) return Fail("SetInputMediaType (audio)");

    if (FAILED(writer_->BeginWriting())) return Fail("BeginWriting");
    REXLOG_INFO("Video export: {}x{} at {} frames a second, {} kbit/s, to {}", width, height, kTicksPerSecond,
                bitrate / 1000, trg::update::Utf8Path(path));
    return true;
  }

  // One frame of top-row-first B G R X pixels, width_ * height_.
  bool WriteVideo(const uint8_t* bgrx, int64_t time, int64_t duration) {
    const DWORD bytes = width_ * height_ * 4;
    return WriteSample(video_stream_, bgrx, bytes, time, duration);
  }

  // Interleaved 16-bit stereo.
  bool WriteAudio(const int16_t* samples, size_t frames, int64_t time) {
    const int64_t duration = int64_t(frames) * kHundredNsPerSecond / kSampleRate;
    return WriteSample(audio_stream_, reinterpret_cast<const uint8_t*>(samples), DWORD(frames * 4), time, duration);
  }

  bool Close() {
    bool ok = true;
    if (writer_) {
      ok = SUCCEEDED(writer_->Finalize());
      if (!ok) REXLOG_ERROR("Video export: the video could not be finished");
      writer_.Reset();
    }
    if (started_) {
      MFShutdown();
      started_ = false;
    }
    return ok;
  }

 private:
  bool WriteSample(DWORD stream, const uint8_t* data, DWORD bytes, int64_t time, int64_t duration) {
    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(bytes, &buffer))) return false;
    BYTE* dest = nullptr;
    if (FAILED(buffer->Lock(&dest, nullptr, nullptr))) return false;
    std::memcpy(dest, data, bytes);
    buffer->Unlock();
    buffer->SetCurrentLength(bytes);
    ComPtr<IMFSample> sample;
    if (FAILED(MFCreateSample(&sample))) return false;
    sample->AddBuffer(buffer.Get());
    sample->SetSampleTime(time);
    sample->SetSampleDuration(duration);
    return SUCCEEDED(writer_->WriteSample(stream, sample.Get()));
  }

  bool Fail(const char* what) {
    REXLOG_ERROR("Video export: {} failed", what);
    return false;
  }

  ComPtr<IMFSinkWriter> writer_;
  DWORD video_stream_ = 0;
  DWORD audio_stream_ = 0;
  uint32_t width_ = 0;
  uint32_t height_ = 0;
  bool started_ = false;
};
#endif

std::atomic<rex::ui::Presenter*> g_presenter{nullptr};
std::atomic<void*> g_window{nullptr};

// Game thread only.
Phase g_phase = Phase::kWaiting;
uint32_t g_first_tick = 0;
uint32_t g_last_tick = UINT32_MAX;
uint32_t g_last_progress = UINT32_MAX;

// A mixer block folded to stereo, and the replay tick (since the first) it arrived on.
struct AudioBlock {
  uint32_t tick = 0;
  int16_t pcm[kBlockSamples * 2] = {};
};

// Shared with the capture thread and the audio thread.
std::mutex g_mutex;
std::condition_variable g_wake;
std::deque<uint32_t> g_frames_asked;  // ticks, since the first
bool g_open_asked = false;            // open the encoder on the next frame copied (from the menus)
bool g_finish = false;
std::vector<AudioBlock> g_audio;  // waiting for the encoder
std::atomic<bool> g_opened{false};
std::atomic<bool> g_audio_on{false};
std::atomic<uint32_t> g_tick_now{0};  // the replay's tick, since the first
std::thread g_thread;

// Counted for the log.
std::atomic<uint32_t> g_frames_written{0};
std::atomic<uint32_t> g_frames_dropped{0};
std::atomic<uint32_t> g_audio_dropped{0};   // blocks left out: the sound had run ahead
std::atomic<uint32_t> g_audio_padded{0};    // silences put in: the sound had fallen behind
std::atomic<bool> g_out_of_step{false};

// For the copy that started this one: "<state> <ticks done> <ticks in all>", state one of starting, recording,
// finished, out-of-step (finished, but the replay left its run partway) or failed. Replaced whole, so it is never
// read half-written.
void WriteProgress(const char* state, uint32_t done, uint32_t total) {
  const std::string file = REXCVAR_GET(gw2_export_progress);
  if (file.empty()) return;
  const std::filesystem::path path(std::u8string(file.begin(), file.end()));
  std::filesystem::path staging = path;
  staging += ".tmp";
  {
    std::ofstream out(staging, std::ios::trunc);
    out << state << ' ' << done << ' ' << total << '\n';
  }
  std::error_code error;
  std::filesystem::rename(staging, path, error);
}

uint32_t g_total_ticks = 0;  // written by the game thread before recording, read when finishing

void Finish(bool ok) {
  REXLOG_INFO("Video export: {} ({} frames written, {} left out; sound: {} blocks left out, {} silences put in)",
              ok ? "finished" : "failed", g_frames_written.load(), g_frames_dropped.load(), g_audio_dropped.load(),
              g_audio_padded.load());
  WriteProgress(!ok ? "failed" : g_out_of_step ? "out-of-step" : "finished", g_total_ticks, g_total_ticks);
  rex::FlushLogging();
  std::_Exit(ok ? 0 : 1);
}

#if defined(_WIN32)
// RGBX rows (stride apart) to top-row-first BGRX, width x height.
void ToBgrx(const rex::ui::RawImage& image, uint32_t width, uint32_t height, std::vector<uint8_t>& out) {
  out.resize(size_t(width) * height * 4);
  for (uint32_t y = 0; y < height; ++y) {
    const uint8_t* src = image.data.data() + y * image.stride;
    uint8_t* dest = out.data() + size_t(y) * width * 4;
    for (uint32_t x = 0; x < width; ++x) {
      dest[0] = src[2];
      dest[1] = src[1];
      dest[2] = src[0];
      dest[3] = 255;
      src += 4;
      dest += 4;
    }
  }
}

void CaptureThread(std::filesystem::path out) {
  Mp4Writer writer;
  uint32_t width = 0;
  uint32_t height = 0;
  std::vector<AudioBlock> audio;
  int64_t audio_written = 0;  // stereo frames given to the encoder
  bool ok = true;
  // The frame shown before the one being written, held back until the next arrives so its duration is known.
  std::vector<uint8_t> held;
  int64_t held_time = -1;
  static const int16_t kSilence[kBlockSamples * 2] = {};

  auto write_held = [&](int64_t until) {
    if (held_time < 0) return;
    if (!writer.WriteVideo(held.data(), held_time, std::max<int64_t>(until - held_time, 1))) ok = false;
    g_frames_written.fetch_add(1, std::memory_order_relaxed);
    held_time = -1;
  };
  auto write_audio = [&](const int16_t* pcm) {
    if (!writer.WriteAudio(pcm, kBlockSamples, audio_written * kHundredNsPerSecond / kSampleRate)) ok = false;
    audio_written += kBlockSamples;
  };

  for (;;) {
    uint32_t tick = 0;
    bool have_frame = false, open = false, finish = false;
    {
      std::unique_lock lock(g_mutex);
      g_wake.wait(lock, [] { return g_open_asked || !g_frames_asked.empty() || g_finish; });
      if (g_open_asked) {
        open = true;
        g_open_asked = false;
      } else if (!g_frames_asked.empty()) {
        tick = g_frames_asked.front();
        g_frames_asked.pop_front();
        have_frame = true;
      } else {
        finish = true;
      }
      audio.swap(g_audio);
      g_audio.clear();
    }

    rex::ui::RawImage image;
    rex::ui::Presenter* presenter = g_presenter.load();
    if (open) {
      // A frame of the menus gives the size; the encoder starts before the replay does.
      if (!presenter || !presenter->CaptureGuestOutput(image)) {
        std::lock_guard lock(g_mutex);
        g_open_asked = true;  // nothing shown yet: the next frame asks again
        continue;
      }
      width = image.width & ~1u;  // the encoder wants even sizes
      height = image.height & ~1u;
      if (!writer.Open(out, width, height)) Finish(false);
      g_opened = true;
      continue;
    }

    if (have_frame) {
      if (presenter && presenter->CaptureGuestOutput(image) && image.width >= width && image.height >= height) {
        const int64_t time = int64_t(tick) * kHundredNsPerSecond / kTicksPerSecond;
        write_held(time);
        ToBgrx(image, width, height, held);
        held_time = time;
      } else {
        g_frames_dropped.fetch_add(1, std::memory_order_relaxed);
      }
    }

    // The sound, kept to the picture: each block belongs at the tick it arrived on (plus the mixer's own lead, as it
    // was for the first block).
    for (const AudioBlock& block : audio) {
      static int64_t lead = INT64_MIN;
      const int64_t due = int64_t(block.tick) * kSamplesPerTick;
      if (lead == INT64_MIN) lead = audio_written - due;
      const int64_t drift = audio_written - (due + lead);
      if (drift > kMaxDriftSamples) {
        g_audio_dropped.fetch_add(1, std::memory_order_relaxed);
        continue;
      }
      for (int64_t behind = -drift; behind > kMaxDriftSamples; behind -= kBlockSamples) {
        write_audio(kSilence);
        g_audio_padded.fetch_add(1, std::memory_order_relaxed);
      }
      write_audio(block.pcm);
    }
    audio.clear();

    if (finish) {
      write_held(held_time + kHundredNsPerSecond / kTicksPerSecond);
      if (!g_opened || !writer.Close()) ok = false;
      Finish(ok);
    }
  }
}
#endif

void Wake(bool open) {
  {
    std::lock_guard lock(g_mutex);
    if (open) g_open_asked = true;
  }
  g_wake.notify_one();
}

void AskForFrame(uint32_t tick) {
  {
    std::lock_guard lock(g_mutex);
    if (g_frames_asked.size() >= kMaxWaitingFrames) {
      g_frames_dropped.fetch_add(1, std::memory_order_relaxed);
      return;
    }
    g_frames_asked.push_back(tick);
  }
  g_wake.notify_one();
}

void KeepHidden() {
#if defined(_WIN32)
  if (!REXCVAR_GET(gw2_export_hidden)) return;
  HWND window = static_cast<HWND>(g_window.load());
  if (window && IsWindowVisible(window)) ShowWindowAsync(window, SW_HIDE);
#endif
}

}  // namespace

bool Requested() { return !REXCVAR_GET(gw2_export_video).empty(); }

void SetPresenter(rex::ui::Presenter* presenter) { g_presenter.store(presenter); }

void SetWindow(void* native_window_handle) {
  g_window.store(native_window_handle);
  if (Requested()) KeepHidden();
}

void EachFrame(const uint8_t* base) {
  if (!Requested()) return;
  KeepHidden();
  switch (g_phase) {
    case Phase::kWaiting: {
      const uint32_t start = LoadBE32(base, kStartState);
      if (start != 0 && start != 3) return;
#if defined(_WIN32)
      const std::string replay = REXCVAR_GET(gw2_export_video);
      const std::string out_text = REXCVAR_GET(gw2_export_out);
      std::filesystem::path out(std::u8string(out_text.begin(), out_text.end()));
      if (out.empty()) out = std::filesystem::path(std::u8string(replay.begin(), replay.end())).replace_extension(".mp4");
      // Hidden, a crash must not leave Windows' "stopped working" box on the player's screen: the copy just closes and
      // the game says the video couldn't be made.
      if (REXCVAR_GET(gw2_export_hidden)) SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
      WriteProgress("starting", 0, 0);
      g_thread = std::thread(CaptureThread, out);
      Wake(true);
      g_phase = Phase::kOpening;
#else
      REXLOG_WARN("Video export: only on Windows so far");
      Finish(false);
#endif
      return;
    }
    case Phase::kOpening: {
      if (!g_opened) {
        Wake(false);  // the capture thread may be waiting for a frame to be shown
        return;
      }
      const std::string replay = REXCVAR_GET(gw2_export_video);
      if (demo::Watch(std::filesystem::path(std::u8string(replay.begin(), replay.end()))) != demo::WatchResult::kStarted) {
        REXLOG_WARN("Video export: {} can't be played", replay);
        Finish(false);
      }
      g_phase = Phase::kRequested;
      return;
    }
    case Phase::kRequested:
    case Phase::kRecording: {
      const demo::ReplayStatus status = demo::Status();
      if (g_phase == Phase::kRequested) {
        if (!status.watching) return;
        g_first_tick = status.tick;
        g_total_ticks = status.ticks > status.tick ? status.ticks - status.tick : 0;
        const int limit = REXCVAR_GET(gw2_export_seconds);
        if (limit > 0) g_total_ticks = std::min<uint32_t>(g_total_ticks, uint32_t(limit) * kTicksPerSecond);
        g_audio_on.store(true);
        g_phase = Phase::kRecording;
      }
      const uint32_t since = status.tick - g_first_tick;
      g_tick_now.store(since, std::memory_order_relaxed);
      if (status.out_of_step) g_out_of_step = true;
      if (!status.watching || status.stopped || status.tick + 2 >= status.ticks || since >= g_total_ticks) {
        g_audio_on.store(false);
        {
          std::lock_guard lock(g_mutex);
          g_finish = true;
        }
        g_wake.notify_one();
        g_phase = Phase::kFinishing;
        return;
      }
      if (since / 30 != g_last_progress) {  // twice a second
        g_last_progress = since / 30;
        WriteProgress("recording", since, g_total_ticks);
      }
      if (status.tick == g_last_tick) return;
      g_last_tick = status.tick;
      AskForFrame(since);
      return;
    }
    case Phase::kFinishing:
      return;
  }
}

// One mixer block (256 samples of six channels, one after another, big-endian floats), folded to stereo the way the
// speakers get it.
void OnAudioBlock(const uint8_t* base, uint32_t samples) {
  if (!g_audio_on.load(std::memory_order_relaxed) || samples == 0) return;
  float stereo[kBlockSamples * 2];
  const auto* input = reinterpret_cast<const float*>(base + samples);
  rex::audio::conversion::sequential_6_BE_to_interleaved_2_LE(stereo, input, kBlockSamples, rex::audio::StereoFold{},
                                                              1.0f);
  AudioBlock block;
  block.tick = g_tick_now.load(std::memory_order_relaxed);
  for (size_t i = 0; i < kBlockSamples * 2; ++i) {
    block.pcm[i] = int16_t(std::clamp(stereo[i], -1.0f, 1.0f) * 32767.0f);
  }
  {
    std::lock_guard lock(g_mutex);
    g_audio.push_back(block);
  }
}

}  // namespace gw2::video_export

// The mixer's block for the speakers (r3 the render client, r4 its driver): it fills a block (its address at r1+88 in
// this function's frame) and hands it to XAudioSubmitRenderDriverFrame, unless filling it failed (r3 below 0).
REX_EXTERN(__imp__sub_82144878);
REX_HOOK_RAW(sub_82144878) {
  const uint32_t frame = ctx.r1.u32 - 112;
  __imp__sub_82144878(ctx, base);
  if (ctx.r3.s32 < 0) return;
  gw2::video_export::OnAudioBlock(base, gw2::LoadBE32(base, frame + 88));
}
