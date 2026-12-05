#pragma once

#include <juce_audio_processors/juce_audio_processors.h>

#include <array>
#include <atomic>
#include <cmath>

namespace retromulator
{
    // The standalone app's playhead: a tempo with play and stop, or incoming MIDI clock when a device sends it.
    // process() runs on the audio thread at the start of each block; getPosition() reports that block's start.
    class StandaloneTransport final : public juce::AudioPlayHead
    {
    public:
        static constexpr double kMinBpm = 20.0, kMaxBpm = 300.0;

        void setBpm(const double bpm) { m_bpm.store(juce::jlimit(kMinBpm, kMaxBpm, bpm)); }
        double getBpm() const { return m_bpm.load(); }

        // Message thread
        void play() { m_request.store(kPlay); }
        void stop() { m_request.store(kStop); }
        bool isPlaying() const { return m_playingOut.load(); }
        // the tempo of incoming MIDI clock, 0 without one
        double getClockBpm() const { return m_clockBpmOut.load(); }

        juce::Optional<PositionInfo> getPosition() const override { return m_info; }

        void process(const juce::MidiBuffer& midi, const int numSamples, const double sampleRate)
        {
            if(sampleRate <= 0.0)
                return;
            const auto timeout = static_cast<int64_t>(sampleRate);
            const bool clock = m_lastClock >= 0 && m_now - m_lastClock < timeout && m_clockTempo > 0.0;
            const double tempo = clock ? m_clockTempo : m_bpm.load();

            m_info = {};
            m_info.setBpm(tempo);
            m_info.setTimeSignature(TimeSignature{});
            m_info.setIsPlaying(m_playing);
            m_info.setPpqPosition(m_beat);
            m_info.setPpqPositionOfLastBarStart(std::floor(m_beat / 4.0) * 4.0);
            m_info.setTimeInSamples(m_now);
            m_info.setTimeInSeconds(static_cast<double>(m_now) / sampleRate);

            switch(m_request.exchange(kNone))
            {
            case kPlay:
                if(!m_playing)
                {
                    m_playing = true;
                    m_beat = 0.0;
                }
                break;
            case kStop:
                m_playing = m_external = false;
                break;
            default:
                break;
            }

            for(const auto meta : midi)
            {
                const auto* d = meta.data;
                if(meta.numBytes < 1)
                    continue;
                const int64_t t = m_now + meta.samplePosition;
                switch(d[0])
                {
                case 0xf8: clockTick(t, sampleRate); break;
                case 0xfa: m_playing = m_external = true; m_ticks = -1; m_beat = 0.0; break;
                case 0xfb: m_playing = m_external = true; break;
                case 0xfc: m_playing = m_external = false; break;
                case 0xf2:
                    if(meta.numBytes >= 3)
                    {
                        // song position counts sixteenths: the next clock lands on it
                        m_ticks = (static_cast<int64_t>(d[1] & 0x7f) | (static_cast<int64_t>(d[2] & 0x7f) << 7)) * 6 - 1;
                        m_beat = static_cast<double>(m_ticks + 1) / 24.0;
                    }
                    break;
                default:
                    break;
                }
            }

            m_now += numSamples;
            const bool clockNow = m_lastClock >= 0 && m_now - m_lastClock < timeout && m_clockTempo > 0.0;
            if(!clockNow)
            {
                m_clockCount = 0;
                m_clockTempo = 0.0;
                // the device went quiet without a Stop
                if(m_external)
                    m_playing = m_external = false;
            }
            if(m_playing)
            {
                if(m_external && clockNow)
                {
                    // between two clocks the beat runs on at the clock's tempo, up to the next tick
                    const double perTick = sampleRate * 60.0 / (m_clockTempo * 24.0);
                    const double since = juce::jmin(1.0, static_cast<double>(m_now - m_lastClock) / perTick);
                    m_beat = (static_cast<double>(juce::jmax<int64_t>(m_ticks, 0)) + (m_ticks >= 0 ? since : 0.0)) / 24.0;
                }
                else
                    m_beat += (clockNow ? m_clockTempo : m_bpm.load()) / 60.0 * numSamples / sampleRate;
            }

            m_playingOut.store(m_playing);
            m_clockBpmOut.store(clockNow ? m_clockTempo : 0.0);
        }

    private:
        enum Request { kNone, kPlay, kStop };

        void clockTick(const int64_t t, const double sampleRate)
        {
            if(m_lastClock >= 0 && t - m_lastClock >= static_cast<int64_t>(sampleRate))
                m_clockCount = 0;
            m_clockTimes[m_clockIndex] = t;
            m_clockIndex = (m_clockIndex + 1) % m_clockTimes.size();
            m_clockCount = juce::jmin(m_clockCount + 1, static_cast<int>(m_clockTimes.size()));
            m_lastClock = t;
            if(m_clockCount >= 3)
            {
                const auto oldest = m_clockTimes[(m_clockIndex + m_clockTimes.size() - static_cast<size_t>(m_clockCount)) % m_clockTimes.size()];
                if(t > oldest)
                {
                    const double bpm = 60.0 * sampleRate * (m_clockCount - 1) / (24.0 * static_cast<double>(t - oldest));
                    if(bpm >= kMinBpm && bpm <= 999.0)
                        m_clockTempo = bpm;
                }
            }
            if(m_external)
            {
                ++m_ticks;
                m_beat = static_cast<double>(m_ticks) / 24.0;
            }
        }

        std::atomic<double> m_bpm{120.0};
        std::atomic<int> m_request{kNone};
        std::atomic<bool> m_playingOut{false};
        std::atomic<double> m_clockBpmOut{0.0};

        // audio thread
        PositionInfo m_info;
        int64_t m_now = 0;
        bool m_playing = false;
        bool m_external = false;	// started by MIDI clock
        double m_beat = 0.0;
        int64_t m_ticks = -1;
        int64_t m_lastClock = -1;
        double m_clockTempo = 0.0;
        std::array<int64_t, 25> m_clockTimes{};
        size_t m_clockIndex = 0;
        int m_clockCount = 0;
    };
}
