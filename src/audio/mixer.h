#pragma once
// XAudio2 2.9 backend, loaded at run time. Ready() is false when xaudio2_9.dll or an output device is missing, and the
// caller then reports "audio unavailable". Main thread only: the one thing that runs on XAudio2's own thread is the
// engine's critical-error callback, which only sets a flag.
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "audio/clips.h"

namespace melange::audio {
class Mixer {
public:
    Mixer();
    ~Mixer();
    Mixer(const Mixer&) = delete;
    Mixer& operator=(const Mixer&) = delete;

    bool Init(std::string* why);  // loads the DLL, creates the engine and the mastering voice
    void Shutdown();              // destroys every voice; safe to call twice
    bool Ready() const;
    void SetMasterVolume(float v);

    // Starts the clip as voice `id`. The mixer keeps a reference to the clip until the engine has let go of the buffer.
    // `music` routes the voice through the music submix (SetMusicGain), which wum.audio.music.suppress silences.
    bool Start(uint32_t id, std::shared_ptr<const Clip> clip, float volume, float pitch, bool loop, std::string* why,
               bool music = false);
    void SetMusicGain(float g);  // 0..1, the submix's volume
    void SetVolume(uint32_t id, float volume);
    void SetPitch(uint32_t id, float ratio);  // frequency ratio, clamped to 0.5..2 (voices are created for up to 2)
    // Stops and flushes. The voice is recycled at once when nothing is left queued on it, else by a later Poll.
    void Stop(uint32_t id);

    // Recycles voices whose buffers have played out or been flushed. Ids that ended on their own (not through Stop) are
    // appended to *ended. If the output device was lost the engine is shut down and every voice counts as ended; Ready()
    // is then false until Init succeeds again.
    void Poll(std::vector<uint32_t>* ended);
    size_t Active() const;  // voices playing; stopped ones that are not yet released are not counted

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};
}  // namespace melange::audio
