#pragma once
// BroFX: весь звук здесь, без зависимостей от JUCE
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <vector>

struct Params {
    float fan = 0, fanSpeed = 22, fanAir = 0.2f;
    float glitch = 0, crush = 0;
    int   division = 1;          // 0=1/8, 1=1/16, 2=1/4
    float tape = 0;
    bool  stop = false;
    float outDb = 0;
};

class BroFX {
public:
    void prepare(double sampleRate) {
        sr = (float) sampleRate;
        size = (int) (sr * 8.0f);
        for (int c = 0; c < 2; ++c) {
            fanBuf[c].assign(size, 0); glBuf[c].assign(size, 0);
            tpBuf[c].assign(size, 0);  stBuf[c].assign(size, 0);
            air[c] = lp[c] = held[c] = 0;
        }
        w = 0; fanPh = wowPh = flutPh = 0; env = 0;
        step = -1; freeBeat = 0; active = false;
        rate = 1; stopDelay = 0; stopGain = 1; holdCount = 0;
        first = true;
    }

    // ppq: позиция в долях из Ableton, отрицательная если транспорт стоит
    void process(float* L, float* R, int n, const Params& p, double bpm, double ppq) {
        float* io[2] = { L, R };
        if (first) { fan = p.fan; speed = p.fanSpeed; tape = p.tape; first = false; }
        if (bpm < 20) bpm = 120;
        const double beatsPerSample = bpm / 60.0 / sr;
        const double stepBeats = p.division == 0 ? 0.5 : p.division == 2 ? 1.0 : 0.25;
        const float out = std::pow(10.0f, p.outDb / 20.0f);
        const float k = 1.0f - std::exp(-1.0f / (0.02f * sr));
        const float inertia = 1.0f - std::exp(-1.0f / (0.4f * sr)); // разгон лопастей
        const int fade = std::max(1, (int) (0.003f * sr));

        for (int i = 0; i < n; ++i) {
            fan  += k * (p.fan - fan);
            tape += k * (p.tape - tape);
            speed += inertia * (p.fanSpeed - speed);

            fanPh  = wrap(fanPh + speed / sr);
            wowPh  = wrap(wowPh + 0.7f / sr);
            flutPh = wrap(flutPh + 7.3f / sr);
            const float blade = 0.5f - 0.5f * std::cos(tau * fanPh);

            const double beat = ppq >= 0 ? ppq + i * beatsPerSample : freeBeat;
            freeBeat = beat + beatsPerSample;
            const long long s = (long long) std::floor(beat / stepBeats);
            if (s != step) {
                step = s;
                const float chance = rnd();
                active = chance < p.glitch;
                if (active) {
                    const int stepLen = (int) (stepBeats / beatsPerSample);
                    const int reps = 2 << (int) (rnd() * 2.999f);   // 2, 4 или 8
                    slice = std::max(fade * 2, std::min(stepLen, size / 2) / reps);
                    reverse = rnd() < 0.3f;
                    start = w; age = 0;
                }
            }

            const float level = std::max(std::fabs(L[i]), std::fabs(R[i]));
            env = level > env ? level : env * (1.0f - 4.0f / sr);

            // tape stop
            if (p.stop) {
                rate = std::max(0.0f, rate - 1.0f / (0.8f * sr));
                stopDelay = std::min(stopDelay + 1.0f - rate, (float) (size - 4));
                stopGain = std::min(1.0f, rate * 4.0f);
            } else if (stopDelay > 0) {             // мягко гасим и возвращаемся
                stopGain -= 1.0f / fade;
                if (stopGain <= 0) { stopGain = 0; stopDelay = 0; rate = 1; }
            } else {
                rate = 1;
                stopGain = std::min(1.0f, stopGain + 1.0f / fade);
            }

            const bool crushOn = p.crush > 0.001f;
            const bool sampleNow = holdCount <= 0;
            if (sampleNow) holdCount = 1 + (int) (p.crush * 24.0f);
            --holdCount;

            for (int c = 0; c < 2; ++c) {
                float x = io[c][i];

                // 1. вентилятор: лопасти режут звук + гребёнка + шум воздуха
                fanBuf[c][w] = x;
                const float comb = read(fanBuf[c], sr * (0.0015f + 0.001f * blade));
                air[c] += 0.12f * ((rnd() * 2 - 1) - air[c]);
                const float chop = 1.0f - 0.85f * blade;
                const float wetFan = 0.7f * (x + comb) * chop
                                   + air[c] * p.fanAir * std::min(env, 0.5f) * (0.3f + blade);
                x += fan * (wetFan - x);

                // 2. глитч: повторы и реверс кусочков в темп
                glBuf[c][w] = x;
                if (active && age >= slice) {
                    const int pos = age % slice;
                    const int idx = (start + (reverse ? slice - 1 - pos : pos)) % size;
                    const float edge = std::min(1.0f, std::min(pos, slice - 1 - pos) / (float) fade);
                    x = glBuf[c][idx] * edge;
                }
                if (crushOn) {
                    const float q = std::pow(2.0f, 12.0f - 9.0f * p.crush);
                    if (sampleNow) held[c] = std::round(x * q) / q;
                    x = held[c];
                }

                // 3. кассета: плывущий питч, насыщение, срез верхов, шипение
                tpBuf[c][w] = x;
                const float d = sr * (0.008f + tape * (0.003f * std::sin(tau * wowPh)
                                                     + 0.00015f * std::sin(tau * flutPh)));
                const float warm = std::tanh(read(tpBuf[c], d) * 2.0f) * 0.55f;
                const float cut = std::min(18000.0f - 14500.0f * tape, sr * 0.45f);
                lp[c] += (1.0f - std::exp(-tau * cut / sr)) * (warm - lp[c]);
                const float hiss = (rnd() * 2 - 1) * 0.02f * std::min(env, 0.5f);
                x += tape * (lp[c] + hiss - x);

                // 4. стоп плёнки
                stBuf[c][w] = x;
                if (stopDelay > 0) x = read(stBuf[c], stopDelay);
                io[c][i] = x * stopGain * out;
            }
            ++age;
            w = (w + 1) % size;
        }
    }

private:
    static constexpr float tau = 6.28318530718f;
    static float wrap(float v) { return v - std::floor(v); }
    float rnd() {
        seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
        return (seed & 0xFFFFFF) / 16777216.0f;
    }
    float read(const std::vector<float>& b, float delay) const {
        float pos = (float) w - delay;
        if (pos < 0) pos += (float) size;
        const int a = (int) pos % size;
        const float f = pos - std::floor(pos);
        return b[a] + f * (b[(a + 1) % size] - b[a]);
    }

    std::vector<float> fanBuf[2], glBuf[2], tpBuf[2], stBuf[2];
    float sr = 44100, air[2] {}, lp[2] {}, held[2] {};
    float fan = 0, speed = 22, tape = 0, fanPh = 0, wowPh = 0, flutPh = 0, env = 0;
    float rate = 1, stopDelay = 0, stopGain = 1;
    int size = 0, w = 0, slice = 1, start = 0, age = 0, holdCount = 0;
    long long step = -1;
    double freeBeat = 0;
    bool active = false, reverse = false, first = true;
    uint32_t seed = 0x12345678;
};
