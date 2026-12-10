#include "audio.h"

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <objbase.h>
#include <xaudio2.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <numbers>
#include <span>
#include <vector>

namespace kakarot::native {
namespace {

struct WaveCue {
    std::vector<BYTE> pcm;
    WAVEFORMATEX format{};
    IXAudio2SourceVoice* voice{};
};

constexpr std::streamoff max_wave_bytes = 8 * 1024 * 1024;
constexpr float max_cue_gain = 4.0f;

std::uint32_t wave_u32(const BYTE* bytes) noexcept
{
    std::uint32_t value{};
    std::memcpy(&value, bytes, sizeof(value));
    return value;
}

bool read_wave(const std::filesystem::path& path, WaveCue& cue)
{
    std::ifstream file(path, std::ios::binary | std::ios::ate);
    const auto size = file.tellg();
    if (size < 44 || size > max_wave_bytes) return false;
    std::vector<BYTE> bytes(static_cast<std::size_t>(size));
    if (!file.seekg(0) || !file.read(reinterpret_cast<char*>(bytes.data()), static_cast<std::streamsize>(size)))
        return false;
    if (std::memcmp(bytes.data(), "RIFF", 4) != 0 || std::memcmp(bytes.data() + 8, "WAVE", 4) != 0)
        return false;

    const auto end = std::uint64_t{8} + wave_u32(bytes.data() + 4);
    if (end < 44 || end > bytes.size()) return false;
    WAVEFORMATEX format{};
    std::span<const BYTE> pcm;
    for (std::uint64_t offset = 12; offset + 8 <= end;) {
        const auto* chunk = bytes.data() + offset;
        const auto length = wave_u32(chunk + 4);
        const auto next = offset + 8 + length + (length & 1);
        if (next > end) return false;
        if (std::memcmp(chunk, "fmt ", 4) == 0 && length >= 16)
            std::memcpy(&format, chunk + 8, 16);
        else if (std::memcmp(chunk, "data", 4) == 0)
            pcm = std::span<const BYTE>(chunk + 8, length);
        offset = next;
    }

    if (format.wFormatTag != WAVE_FORMAT_PCM || format.wBitsPerSample != 16 ||
        !format.nChannels || format.nChannels > XAUDIO2_MAX_AUDIO_CHANNELS ||
        format.nSamplesPerSec < XAUDIO2_MIN_SAMPLE_RATE || format.nSamplesPerSec > XAUDIO2_MAX_SAMPLE_RATE ||
        format.nBlockAlign != format.nChannels * 2 ||
        format.nAvgBytesPerSec != format.nSamplesPerSec * format.nBlockAlign ||
        pcm.empty() || pcm.size() % format.nBlockAlign != 0)
        return false;
    cue.format = format;
    cue.pcm.assign(pcm.begin(), pcm.end());
    return true;
}

void make_tone(WaveCue& cue)
{
    constexpr UINT32 rate = 44100;
    constexpr float gain = 0.35f;
    // Exactly 220 periods over the loop, as in the original fishing cue.
    constexpr float radians_per_sample = 2.0f * std::numbers::pi_v<float> * 220.0f / rate;
    cue.format = {WAVE_FORMAT_PCM, 1, rate, rate * 2, 2, 16, 0};
    cue.pcm.resize(rate * sizeof(std::int16_t));
    for (UINT32 i = 0; i < rate; ++i) {
        const auto sample = static_cast<std::int16_t>(std::sin(radians_per_sample * i) * gain * 32767.0f);
        std::memcpy(cue.pcm.data() + i * sizeof(sample), &sample, sizeof(sample));
    }
}

float bounded(float value, float low, float high, float default_value) noexcept
{
    return std::isnan(value) ? default_value : std::clamp(value, low, high);
}

bool silence(const WaveCue& cue) noexcept
{
    if (!cue.voice) return false;
    const auto stopped = cue.voice->Stop();
    const auto flushed = cue.voice->FlushSourceBuffers();
    return SUCCEEDED(stopped) && SUCCEEDED(flushed);
}

XAUDIO2_BUFFER source_buffer(const WaveCue& cue) noexcept
{
    XAUDIO2_BUFFER buffer{};
    buffer.AudioBytes = static_cast<UINT32>(cue.pcm.size());
    buffer.pAudioData = cue.pcm.data();
    return buffer;
}

}

struct CueAudio::Impl {
    HMODULE library{};
    IXAudio2* engine{};
    IXAudio2MasteringVoice* master{};
    UINT32 channels{};
    DWORD com_owner{};
    WaveCue beacon;
    WaveCue reached;
    WaveCue item;
    WaveCue enemy;
    WaveCue support;
    WaveCue sine;
    bool tone_playing{};

    ~Impl()
    {
        for (const auto* cue : {&beacon, &reached, &item, &enemy, &support, &sine}) {
            if (cue->voice) cue->voice->DestroyVoice();
        }
        if (master) master->DestroyVoice();
        if (engine) engine->Release();
        if (library) FreeLibrary(library);
        if (com_owner == GetCurrentThreadId()) CoUninitialize();
    }

    bool initialize(const std::filesystem::path& sounds)
    {
        if (!read_wave(sounds / L"beacon.wav", beacon) || !read_wave(sounds / L"arrived.wav", reached))
            return false;
        read_wave(sounds / L"item.wav", item);
        read_wave(sounds / L"enemy.wav", enemy);
        read_wave(sounds / L"support.wav", support);
        make_tone(sine);

        const auto apartment = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (SUCCEEDED(apartment)) com_owner = GetCurrentThreadId();
        else if (apartment != RPC_E_CHANGED_MODE) return false;

        library = LoadLibraryExW(L"xaudio2_9.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!library) return false;
        using CreateEngine = HRESULT (WINAPI*)(IXAudio2**, UINT32, XAUDIO2_PROCESSOR);
        const auto create = reinterpret_cast<CreateEngine>(GetProcAddress(library, "XAudio2Create"));
        if (!create || FAILED(create(&engine, 0, XAUDIO2_DEFAULT_PROCESSOR)) ||
            FAILED(engine->CreateMasteringVoice(&master))) return false;

        XAUDIO2_VOICE_DETAILS details{};
        master->GetVoiceDetails(&details);
        channels = details.InputChannels;
        if (!channels || channels > XAUDIO2_MAX_AUDIO_CHANNELS) return false;

        if (!create_voice(beacon) || !create_voice(reached) || !create_voice(sine)) return false;
        // A missing optional category cue stays silent without affecting the beacon.
        if (!item.pcm.empty()) create_voice(item);
        if (!enemy.pcm.empty()) create_voice(enemy);
        if (!support.pcm.empty()) create_voice(support);
        // XAudio supplies the standard mono mapping up through eight output channels.
        return channels <= 8 || spatialize(sine, 0.0f);
    }

    bool create_voice(WaveCue& cue) const noexcept
    {
        return SUCCEEDED(engine->CreateSourceVoice(&cue.voice, &cue.format));
    }

    bool spatialize(const WaveCue& cue, float pan) const noexcept
    {
        if (cue.format.nChannels != 1) return true;
        std::array<float, XAUDIO2_MAX_AUDIO_CHANNELS> matrix{};
        if (channels == 1) {
            matrix[0] = 1.0f;
        } else {
            const auto angle = (bounded(pan, -1.0f, 1.0f, 0.0f) + 1.0f) * std::numbers::pi_v<float> * 0.25f;
            matrix[0] = std::max(0.0f, std::cos(angle));
            matrix[1] = std::sin(angle);
        }
        return SUCCEEDED(cue.voice->SetOutputMatrix(master, 1, channels, matrix.data()));
    }

    bool play(const WaveCue& cue, float pan, float gain, float pitch) const noexcept
    {
        if (!silence(cue) || !spatialize(cue, pan) ||
            FAILED(cue.voice->SetVolume(bounded(gain, 0.0f, max_cue_gain, 0.0f))) ||
            FAILED(cue.voice->SetFrequencyRatio(bounded(pitch, 0.5f, 2.0f, 1.0f))))
            return false;
        auto buffer = source_buffer(cue);
        buffer.Flags = XAUDIO2_END_OF_STREAM;
        return SUCCEEDED(cue.voice->SubmitSourceBuffer(&buffer)) && SUCCEEDED(cue.voice->Start());
    }
};

CueAudio::CueAudio() = default;
CueAudio::~CueAudio() = default;

bool CueAudio::start(const std::filesystem::path& sounds)
{
    if (ready()) return true;
    if (sounds.empty()) return false;
    auto mixer = std::make_unique<Impl>();
    if (!mixer->initialize(sounds)) return false;
    mixer_ = std::move(mixer);
    return true;
}

bool CueAudio::ready() const noexcept
{
    return static_cast<bool>(mixer_);
}

bool CueAudio::ping(float pan, float gain, float pitch) noexcept
{
    return mixer_ && mixer_->play(mixer_->beacon, pan, gain, pitch);
}

bool CueAudio::cue(std::string_view name, float pan, float gain, float pitch) noexcept
{
    if (!mixer_) return false;
    if (name == "item") return mixer_->play(mixer_->item, pan, gain, pitch);
    if (name == "enemy") return mixer_->play(mixer_->enemy, pan, gain, pitch);
    if (name == "support") return mixer_->play(mixer_->support, pan, gain, pitch);
    return false;
}

bool CueAudio::arrival() noexcept
{
    if (!mixer_) return false;
    silence(mixer_->beacon);
    return mixer_->play(mixer_->reached, 0.0f, 1.0f, 1.0f);
}

bool CueAudio::tone(float gain, float pitch) noexcept
{
    if (!mixer_) return false;
    const auto& cue = mixer_->sine;
    if (FAILED(cue.voice->SetVolume(bounded(gain, 0.0f, 1.0f, 0.0f))) ||
        FAILED(cue.voice->SetFrequencyRatio(bounded(pitch, 0.5f, 2.0f, 1.0f))))
        return false;
    if (mixer_->tone_playing) return true;
    auto buffer = source_buffer(cue);
    buffer.LoopCount = XAUDIO2_LOOP_INFINITE;
    mixer_->tone_playing = SUCCEEDED(cue.voice->SubmitSourceBuffer(&buffer)) && SUCCEEDED(cue.voice->Start());
    if (!mixer_->tone_playing) silence(cue);
    return mixer_->tone_playing;
}

void CueAudio::tone_stop() noexcept
{
    if (!mixer_ || !mixer_->tone_playing) return;
    silence(mixer_->sine);
    mixer_->tone_playing = false;
}

void CueAudio::stop() noexcept
{
    if (!mixer_) return;
    for (const auto* cue : {&mixer_->beacon, &mixer_->reached, &mixer_->item, &mixer_->enemy})
        silence(*cue);
    tone_stop();
}

}
