#pragma once

#include "params/ParamSpec.h"

#include <array>
#include <string>

namespace autosynth
{

// Indices into parameterList(), resolved once so the audio thread never looks up strings.
struct ParamIndices
{
    struct Osc
    {
        int enable, level, pan, wavetable, position, warpMode, warpAmount, octave, semitone, fine,
            unisonVoices, unisonDetune, unisonSpread, unisonBlend, unisonStack, unisonDetunePower, unisonFrameSpread,
            phase, phaseRandom, destination, fmSource, fmAmount, rmSource, rmAmount, syncSource;
    };
    struct Filter
    {
        int enable, type, cutoff, resonance, drive, keytrack, formant, mix, blend, spread;
    };
    struct Env
    {
        int delay, attack, hold, decay, sustain, release, curve, attackCurve, decayCurve, releaseCurve;
    };
    struct Lfo
    {
        int shape, rate, sync, syncRate, mode, phase, fade, delay, smooth;
    };
    struct ModSlot
    {
        int source, destination, amount, scaleSource, curve, bipolar;
    };

    int masterVolume, voiceMode, polyphony, voicePriority, glideTime, glideAlways, glideSlope, glideOctaveScale, pitchBendRange, velocitySensitivity,
        transpose, masterTune, pitchOffset, oversampling;
    std::array<int, kNumMacros> macro {};
    std::array<Osc, kNumOscillators> osc {};
    int subEnable, subLevel, subWaveform, subOctave, subPan, subDestination;
    int noiseEnable, noiseLevel, noiseType, noisePan, noiseDestination;
    int filterRouting;
    std::array<Filter, kNumFilters> filter {};
    std::array<Env, kNumEnvelopes> env {};
    std::array<Lfo, kNumLfos> lfo {};
    std::array<ModSlot, kNumModSlots> mod {};

    int distEnable, distType, distDrive, distTone, distMix, distMode, distFilterMode, distFilterType, distFilterCutoff, distFilterResonance;
    int compEnable, compThreshold, compRatio, compAttack, compRelease, compMakeup, compMix;
    int compMode, compInputGain, compLowFreq, compHighFreq, compUpRatio, compDownward, compUpward;
    std::array<int, 3> compBandThreshold {}, compBandUpThreshold {}, compBandGain {};  // low, mid, high
    int chorusEnable, chorusRate, chorusDepth, chorusDelay, chorusFeedback, chorusMix;
    int phaserEnable, phaserRate, phaserDepth, phaserCentre, phaserFeedback, phaserMix;
    int eqEnable, eqLowMode, eqLowFreq, eqLowGain, eqLowResonance, eqMidMode, eqMidFreq, eqMidGain, eqMidQ, eqHighMode, eqHighFreq,
        eqHighGain, eqHighResonance, eqMix;
    int delayEnable, delayTime, delaySync, delayDivision, delayFeedback, delayPingPong, delayHighCut, delayLowCut, delayMix;
    int reverbEnable, reverbSize, reverbDecay, reverbDamping, reverbPreDelay, reverbWidth, reverbMix;
    int reverbModRate, reverbModDepth, reverbLowShelfFreq, reverbLowShelfGain, reverbHighShelfFreq, reverbHighShelfGain;
    int flangerEnable, flangerRate, flangerSync, flangerDivision, flangerDepth, flangerDelay, flangerFeedback, flangerStereoPhase, flangerMix;
    int filterFxEnable, filterFxType, filterFxCutoff, filterFxResonance, filterFxDrive, filterFxBlend, filterFxSpread, filterFxFormant, filterFxMix;
    std::array<int, kNumEffects> fxOrder {};  // fxorder_<id>, in choices::effects() order

    static const ParamIndices& get()
    {
        static const ParamIndices p;
        return p;
    }

private:
    ParamIndices()
    {
        auto I = [] (const std::string& id) { return paramIndex (id); };
        masterVolume = I ("master_volume");
        voiceMode = I ("voice_mode");
        polyphony = I ("polyphony");
        glideTime = I ("glide_time");
        glideAlways = I ("glide_always");
        voicePriority = I ("voice_priority");
        glideSlope = I ("glide_slope");
        glideOctaveScale = I ("glide_octave_scale");
        pitchBendRange = I ("pitch_bend_range");
        velocitySensitivity = I ("velocity_sensitivity");
        transpose = I ("transpose");
        masterTune = I ("master_tune");
        pitchOffset = I ("pitch_offset");
        oversampling = I ("oversampling");
        for (int i = 0; i < kNumMacros; ++i)
            macro[(size_t) i] = I ("macro" + std::to_string (i + 1));

        for (int i = 0; i < kNumOscillators; ++i)
        {
            const std::string o = "osc" + std::to_string (i + 1) + "_";
            auto& x = osc[(size_t) i];
            x.enable = I (o + "enable");
            x.level = I (o + "level");
            x.pan = I (o + "pan");
            x.wavetable = I (o + "wavetable");
            x.position = I (o + "position");
            x.warpMode = I (o + "warp_mode");
            x.warpAmount = I (o + "warp_amount");
            x.octave = I (o + "octave");
            x.semitone = I (o + "semitone");
            x.fine = I (o + "fine");
            x.unisonVoices = I (o + "unison_voices");
            x.unisonDetune = I (o + "unison_detune");
            x.unisonSpread = I (o + "unison_spread");
            x.unisonBlend = I (o + "unison_blend");
            x.unisonStack = I (o + "unison_stack");
            x.unisonDetunePower = I (o + "unison_detune_power");
            x.unisonFrameSpread = I (o + "unison_frame_spread");
            x.phase = I (o + "phase");
            x.phaseRandom = I (o + "phase_random");
            x.destination = I (o + "destination");
            x.fmSource = I (o + "fm_source");
            x.fmAmount = I (o + "fm_amount");
            x.rmSource = I (o + "rm_source");
            x.rmAmount = I (o + "rm_amount");
            x.syncSource = I (o + "sync_source");
        }

        subEnable = I ("sub_enable");
        subLevel = I ("sub_level");
        subWaveform = I ("sub_waveform");
        subOctave = I ("sub_octave");
        subPan = I ("sub_pan");
        subDestination = I ("sub_destination");
        noiseEnable = I ("noise_enable");
        noiseLevel = I ("noise_level");
        noiseType = I ("noise_type");
        noisePan = I ("noise_pan");
        noiseDestination = I ("noise_destination");

        filterRouting = I ("filter_routing");
        for (int i = 0; i < kNumFilters; ++i)
        {
            const std::string f = "filter" + std::to_string (i + 1) + "_";
            auto& x = filter[(size_t) i];
            x.enable = I (f + "enable");
            x.type = I (f + "type");
            x.cutoff = I (f + "cutoff");
            x.resonance = I (f + "resonance");
            x.drive = I (f + "drive");
            x.keytrack = I (f + "keytrack");
            x.formant = I (f + "formant");
            x.mix = I (f + "mix");
            x.blend = I (f + "blend");
            x.spread = I (f + "spread");
        }
        for (int i = 0; i < kNumEnvelopes; ++i)
        {
            const std::string e = "env" + std::to_string (i + 1) + "_";
            auto& x = env[(size_t) i];
            x.delay = I (e + "delay");
            x.attack = I (e + "attack");
            x.hold = I (e + "hold");
            x.decay = I (e + "decay");
            x.sustain = I (e + "sustain");
            x.release = I (e + "release");
            x.curve = I (e + "curve");
            x.attackCurve = I (e + "attack_curve");
            x.decayCurve = I (e + "decay_curve");
            x.releaseCurve = I (e + "release_curve");
        }
        for (int i = 0; i < kNumLfos; ++i)
        {
            const std::string l = "lfo" + std::to_string (i + 1) + "_";
            auto& x = lfo[(size_t) i];
            x.shape = I (l + "shape");
            x.rate = I (l + "rate");
            x.sync = I (l + "sync");
            x.syncRate = I (l + "sync_rate");
            x.mode = I (l + "mode");
            x.phase = I (l + "phase");
            x.fade = I (l + "fade");
            x.delay = I (l + "delay");
            x.smooth = I (l + "smooth");
        }
        for (int i = 0; i < kNumModSlots; ++i)
        {
            const std::string m = "mod" + std::to_string (i + 1) + "_";
            mod[(size_t) i] = { I (m + "source"), I (m + "destination"), I (m + "amount"),
                                I (m + "scale_source"), I (m + "curve"), I (m + "bipolar") };
        }

        distEnable = I ("dist_enable"); distType = I ("dist_type"); distDrive = I ("dist_drive");
        distTone = I ("dist_tone"); distMix = I ("dist_mix"); distMode = I ("dist_mode");
        distFilterMode = I ("dist_filter_mode"); distFilterType = I ("dist_filter_type");
        distFilterCutoff = I ("dist_filter_cutoff"); distFilterResonance = I ("dist_filter_resonance");
        compEnable = I ("comp_enable"); compThreshold = I ("comp_threshold"); compRatio = I ("comp_ratio");
        compAttack = I ("comp_attack"); compRelease = I ("comp_release"); compMakeup = I ("comp_makeup"); compMix = I ("comp_mix");
        compMode = I ("comp_mode"); compInputGain = I ("comp_input_gain"); compLowFreq = I ("comp_low_freq");
        compHighFreq = I ("comp_high_freq"); compUpRatio = I ("comp_up_ratio"); compDownward = I ("comp_downward"); compUpward = I ("comp_upward");
        for (int b = 0; b < 3; ++b)
        {
            const std::string band = b == 0 ? "comp_low_" : (b == 1 ? "comp_mid_" : "comp_high_");
            compBandThreshold[(size_t) b] = I (band + "threshold");
            compBandUpThreshold[(size_t) b] = I (band + "up_threshold");
            compBandGain[(size_t) b] = I (band + "gain");
        }
        chorusEnable = I ("chorus_enable"); chorusRate = I ("chorus_rate"); chorusDepth = I ("chorus_depth");
        chorusDelay = I ("chorus_delay"); chorusFeedback = I ("chorus_feedback"); chorusMix = I ("chorus_mix");
        phaserEnable = I ("phaser_enable"); phaserRate = I ("phaser_rate"); phaserDepth = I ("phaser_depth");
        phaserCentre = I ("phaser_centre"); phaserFeedback = I ("phaser_feedback"); phaserMix = I ("phaser_mix");
        eqEnable = I ("eq_enable"); eqLowMode = I ("eq_low_mode"); eqLowFreq = I ("eq_low_freq"); eqLowGain = I ("eq_low_gain");
        eqLowResonance = I ("eq_low_resonance"); eqMidMode = I ("eq_mid_mode");
        eqMidFreq = I ("eq_mid_freq"); eqMidGain = I ("eq_mid_gain"); eqMidQ = I ("eq_mid_q"); eqHighMode = I ("eq_high_mode");
        eqHighFreq = I ("eq_high_freq"); eqHighGain = I ("eq_high_gain"); eqHighResonance = I ("eq_high_resonance"); eqMix = I ("eq_mix");
        delayEnable = I ("delay_enable"); delayTime = I ("delay_time"); delaySync = I ("delay_sync");
        delayDivision = I ("delay_division"); delayFeedback = I ("delay_feedback"); delayPingPong = I ("delay_pingpong");
        delayHighCut = I ("delay_highcut"); delayLowCut = I ("delay_lowcut"); delayMix = I ("delay_mix");
        reverbEnable = I ("reverb_enable"); reverbSize = I ("reverb_size"); reverbDecay = I ("reverb_decay");
        reverbDamping = I ("reverb_damping"); reverbPreDelay = I ("reverb_predelay"); reverbWidth = I ("reverb_width");
        reverbMix = I ("reverb_mix");
        reverbModRate = I ("reverb_mod_rate"); reverbModDepth = I ("reverb_mod_depth");
        reverbLowShelfFreq = I ("reverb_low_shelf_freq"); reverbLowShelfGain = I ("reverb_low_shelf_gain");
        reverbHighShelfFreq = I ("reverb_high_shelf_freq"); reverbHighShelfGain = I ("reverb_high_shelf_gain");
        flangerEnable = I ("flanger_enable"); flangerRate = I ("flanger_rate"); flangerSync = I ("flanger_sync");
        flangerDivision = I ("flanger_division"); flangerDepth = I ("flanger_depth"); flangerDelay = I ("flanger_delay");
        flangerFeedback = I ("flanger_feedback"); flangerStereoPhase = I ("flanger_stereo_phase"); flangerMix = I ("flanger_mix");
        filterFxEnable = I ("filterfx_enable"); filterFxType = I ("filterfx_type"); filterFxCutoff = I ("filterfx_cutoff");
        filterFxResonance = I ("filterfx_resonance"); filterFxDrive = I ("filterfx_drive"); filterFxBlend = I ("filterfx_blend");
        filterFxSpread = I ("filterfx_spread"); filterFxFormant = I ("filterfx_formant"); filterFxMix = I ("filterfx_mix");
        for (int e = 0; e < kNumEffects; ++e)
            fxOrder[(size_t) e] = I ("fxorder_" + choices::effects()[(size_t) e].id);
    }
};

} // namespace autosynth
