#pragma once
#include "ParametricEQ.h"
#include "DynamicEQ.h"
#include "MultibandCompressor.h"
#include "BroadbandCompressor.h"
#include "GlueCompressor.h"
#include "HarmonicExciter.h"
#include "StereoImager.h"
#include "SoftClipper.h"
#include "LookaheadLimiter.h"

namespace ai_master {

struct MasteringChainSettings {
    bool globalBypass = false;
    float inputGainDb = 0.0f;
    float outputGainDb = 0.0f;

    ParametricEQParams eq;
    DynamicEQParams dynamicEq;
    MultibandCompressorParams multiband;
    BroadbandCompressorParams broadband;
    GlueCompressorParams glue;
    HarmonicExciterParams exciter;
    StereoImagerParams imager;
    SoftClipperParams clipper;
    LookaheadLimiterParams limiter;
};

// Immutable prepared coefficient snapshot built strictly OFF the audio thread
// and transferred into the audio callback via WaitFreeTripleBuffer.
struct PreparedChainSnapshot {
    uint64_t version = 0;
    bool globalBypass = false;
    float inputGain = 1.0f;
    float outputGain = 1.0f;
    float emergencyCeil = 0.96605f;
    int expectedLatencySamples = 0;

    ParametricEQCoeffs eq;
    DynamicEQCoeffs dynamicEq;
    MultibandCoeffs multiband;
    BroadbandCoeffs broadband;
    GlueCoeffs glue;
    HarmonicExciterCoeffs exciter;
    StereoImagerCoeffs imager;
    SoftClipperCoeffs clipper;
    LookaheadLimiterCoeffs limiter;
};

struct ChainMeterSnapshot {
    float dynEqLowGrDb = 0.0f;
    float dynEqHighGrDb = 0.0f;
    float mbLowGrDb = 0.0f;
    float mbMidGrDb = 0.0f;
    float mbHighGrDb = 0.0f;
    float broadbandGrDb = 0.0f;
    float glueGrDb = 0.0f;
    float limiterGrDb = 0.0f;
    float stereoCorrelation = 1.0f;
    bool emergencyLimiterTriggered = false;
};

class MasteringChain {
public:
    // Control-thread ONLY: precomputes all biquad coeffs, envelopes, LUTs, and gains off the audio thread
    static PreparedChainSnapshot prepareSnapshot(const MasteringChainSettings& s, double sampleRate, uint64_t version = 0) noexcept {
        PreparedChainSnapshot out;
        out.version = version;
        out.globalBypass = s.globalBypass;
        out.inputGain = dbToGain(std::clamp(s.inputGainDb, -24.0f, 24.0f));
        out.outputGain = dbToGain(std::clamp(s.outputGainDb, -24.0f, 12.0f));
        out.emergencyCeil = dbToGain(-0.3f);

        out.eq = ParametricEQ::prepareCoeffs(s.eq, sampleRate);
        out.dynamicEq = DynamicEQ::prepareCoeffs(s.dynamicEq, sampleRate);
        out.multiband = MultibandCompressor::prepareCoeffs(s.multiband, sampleRate);
        out.broadband = BroadbandCompressor::prepareCoeffs(s.broadband, sampleRate);
        out.glue = GlueCompressor::prepareCoeffs(s.glue, sampleRate);
        out.exciter = HarmonicExciter::prepareCoeffs(s.exciter, sampleRate);
        out.imager = StereoImager::prepareCoeffs(s.imager, sampleRate);
        out.clipper = SoftClipper::prepareCoeffs(s.clipper);
        out.limiter = LookaheadLimiter::prepareCoeffs(s.limiter, sampleRate);
        out.expectedLatencySamples = (s.globalBypass || !out.limiter.enabled) ? 0 : out.limiter.delaySamples;
        return out;
    }

    void prepare(double sampleRate, int maxBlockSize = 2048) noexcept {
        sampleRate_ = std::max(8000.0, sampleRate);
        smoothInputGain_.prepare(sampleRate_, 0.015f);
        smoothOutputGain_.prepare(sampleRate_, 0.015f);

        eq_.prepare(sampleRate_);
        dynamicEq_.prepare(sampleRate_);
        multiband_.prepare(sampleRate_);
        broadband_.prepare(sampleRate_);
        glue_.prepare(sampleRate_);
        exciter_.prepare(sampleRate_);
        imager_.prepare(sampleRate_);
        clipper_.prepare(sampleRate_);
        limiter_.prepare(sampleRate_, maxBlockSize);

        const auto snap = prepareSnapshot(settings_, sampleRate_, 1);
        applyPreparedSnapshotImmediate(snap);
    }

    void reset() noexcept {
        eq_.reset();
        dynamicEq_.reset();
        multiband_.reset();
        broadband_.reset();
        glue_.reset();
        exciter_.reset();
        imager_.reset();
        clipper_.reset();
        limiter_.reset();
    }

    // Convenience helper for single-threaded test harnesses
    void setParameters(const MasteringChainSettings& s) noexcept {
        settings_ = s;
        applyPreparedSnapshot(prepareSnapshot(s, sampleRate_, activeSnap_.version + 1));
    }

    void applyPreparedSnapshotImmediate(const PreparedChainSnapshot& snap) noexcept {
        activeSnap_ = snap;
        smoothInputGain_.reset(snap.inputGain);
        smoothOutputGain_.reset(snap.outputGain);
        eq_.applyPreparedCoeffsImmediate(snap.eq);
        dynamicEq_.applyPreparedCoeffs(snap.dynamicEq);
        multiband_.applyPreparedCoeffs(snap.multiband);
        broadband_.applyPreparedCoeffs(snap.broadband);
        glue_.applyPreparedCoeffs(snap.glue);
        exciter_.applyPreparedCoeffs(snap.exciter);
        imager_.applyPreparedCoeffsImmediate(snap.imager);
        clipper_.applyPreparedCoeffs(snap.clipper);
        limiter_.applyPreparedCoeffsImmediate(snap.limiter);
    }

    // Real-time audio thread entry point: purely POD assignment + smooth parameter targets. Zero trig/exp/pow/alloc.
    void applyPreparedSnapshot(const PreparedChainSnapshot& snap) noexcept {
        activeSnap_ = snap;
        smoothInputGain_.setTarget(snap.inputGain);
        smoothOutputGain_.setTarget(snap.outputGain);
        eq_.applyPreparedCoeffs(snap.eq);
        dynamicEq_.applyPreparedCoeffs(snap.dynamicEq);
        multiband_.applyPreparedCoeffs(snap.multiband);
        broadband_.applyPreparedCoeffs(snap.broadband);
        glue_.applyPreparedCoeffs(snap.glue);
        exciter_.applyPreparedCoeffs(snap.exciter);
        imager_.applyPreparedCoeffs(snap.imager);
        clipper_.applyPreparedCoeffs(snap.clipper);
        limiter_.applyPreparedCoeffs(snap.limiter);
    }

    int getLatencySamples() const noexcept {
        return activeSnap_.globalBypass ? 0 : limiter_.getLatencySamples();
    }

    void process(float* chL, float* chR, int numSamples) noexcept {
        if (!chL || numSamples <= 0) return;

        if (activeSnap_.globalBypass) {
            meters_ = ChainMeterSnapshot{};
            return;
        }

        // 1. Input Gain (smoothed)
        for (int i = 0; i < numSamples; ++i) {
            const float g = smoothInputGain_.next();
            chL[i] = sanitizeSample(chL[i] * g);
            if (chR) chR[i] = sanitizeSample(chR[i] * g);
        }

        // 2. Parametric EQ (7-band)
        eq_.process(chL, chR, numSamples);

        // 3. Dynamic EQ (2-band)
        dynamicEq_.process(chL, chR, numSamples);

        // 4. Multiband Compressor (3-band LR4)
        multiband_.process(chL, chR, numSamples);

        // 5. Broadband Compressor
        broadband_.process(chL, chR, numSamples);

        // 6. Glue Compressor
        glue_.process(chL, chR, numSamples);

        // 7. Harmonic Exciter
        exciter_.process(chL, chR, numSamples);

        // 8. Stereo Imager + Mono Maker
        imager_.process(chL, chR, numSamples);

        // 9. Soft Clipper
        clipper_.process(chL, chR, numSamples);

        // 10. Lookahead True-Peak Limiter + Emergency Safety Limiter
        limiter_.process(chL, chR, numSamples);

        // 11. Output Gain (smoothed) + final emergency brickwall safeguard
        const float emergencyCeil = activeSnap_.emergencyCeil;
        for (int i = 0; i < numSamples; ++i) {
            const float g = smoothOutputGain_.next();
            float outL = sanitizeSample(chL[i] * g);
            float outR = chR ? sanitizeSample(chR[i] * g) : outL;
            if (activeSnap_.limiter.emergencyLimiter) {
                const float pk = std::max(std::abs(outL), std::abs(outR));
                if (pk > emergencyCeil && pk > 1e-6f) {
                    const float trim = emergencyCeil / pk;
                    outL *= trim;
                    outR *= trim;
                }
            }
            chL[i] = outL;
            if (chR) chR[i] = outR;
        }

        meters_.dynEqLowGrDb = dynamicEq_.getLowMidGrDb();
        meters_.dynEqHighGrDb = dynamicEq_.getHighMidGrDb();
        meters_.mbLowGrDb = multiband_.getLowGrDb();
        meters_.mbMidGrDb = multiband_.getMidGrDb();
        meters_.mbHighGrDb = multiband_.getHighGrDb();
        meters_.broadbandGrDb = broadband_.getGrDb();
        meters_.glueGrDb = glue_.getGrDb();
        meters_.limiterGrDb = limiter_.getGrDb();
        meters_.stereoCorrelation = imager_.getLastCorrelation();
        meters_.emergencyLimiterTriggered = limiter_.wasEmergencyTriggered();
    }

    const ChainMeterSnapshot& getMeters() const noexcept { return meters_; }

private:
    double sampleRate_ = 48000.0;
    MasteringChainSettings settings_;
    PreparedChainSnapshot activeSnap_;
    SmoothParam smoothInputGain_, smoothOutputGain_;

    ParametricEQ eq_;
    DynamicEQ dynamicEq_;
    MultibandCompressor multiband_;
    BroadbandCompressor broadband_;
    GlueCompressor glue_;
    HarmonicExciter exciter_;
    StereoImager imager_;
    SoftClipper clipper_;
    LookaheadLimiter limiter_;

    ChainMeterSnapshot meters_;
};

} // namespace ai_master
