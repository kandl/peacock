// aura_programs.h - Aura's factory bank: Init, then 127 programs in ten blocks of a kind
// (PAD, ORGAN, BELL, CHIME, DRONE, KEYS, BASS, LEAD, TEXTURE, FX).
//
// SPDX-License-Identifier: MIT
//
// Each program is the Init patch with the parameters it names changed (keyed overrides), so a
// parameter added later keeps its default in every program. A row's Output levels its program to
// Init on the set's shared phrase (-18.05 LUFS); program() then lowers every program but Init by
// kBankDb (-2.8 dB), so the bank's median sits at the set's -20.9 LUFS. No program peaks over
// -1 dBFS with eight notes at velocity 127.
//
// Init is a plain additive saw: twenty-four partials at 1/h, nothing moving, Damping 40 % so the
// top of the spectrum falls away as a real body would, and the spectral filter wide open.

#ifndef AURA_PROGRAMS_H
#define AURA_PROGRAMS_H

void Aura::addPrograms()
{
    program("Init", {});

    // ---------------------------------------------------------------------------------- PAD
    // Held chords that will not stand still: Bloom lets the partials in one after another, Drift
    // pulls each one off its harmonic, Shimmer makes the top of the spectrum twinkle. Long
    // attacks and releases, Damping low so the body holds, Width wide.
    program("PAD Aurora", {{kSpA, "Organ"}, {kSpB, "Glass"}, {kMorph, 45}, {kTilt, -12},
                     {kCut, 5200}, {kEmph, 22}, {kDrift, 26}, {kDRate, 0.22f}, {kShimmer, 30}, {kSRate, 1.4f},
                     {kBloom, 45}, {kDamp, 12}, {kDetune, 7}, {kWidth, 85}, {kAtk, 900}, {kDec, 4000},
                     {kRel, 3200}, {kMAtk, 2400}, {kMSus, 70}, {kEnvCut, 26}, {kVel, 45}});
    program("PAD Slow Bloom", {{kOut, 1}, {kSpA, "Saw"}, {kSpB, "Hollow"}, {kMorph, 60}, {kTilt, -20},
                     {kCut, 3600}, {kDrift, 18}, {kDRate, 0.15f}, {kBloom, 80}, {kDamp, 8}, {kDetune, 5},
                     {kWidth, 78}, {kAtk, 1400}, {kRel, 4000}, {kVel, 40}});
    program("PAD Glass Choir", {{kOut, -1.5f}, {kSpA, "Glass"}, {kSpB, "Even"}, {kMorph, 30}, {kOddEven, 18},
                     {kCut, 7000}, {kEmph, 18}, {kDrift, 30}, {kDRate, 0.3f}, {kShimmer, 44}, {kSRate, 2.6f},
                     {kBloom, 35}, {kDamp, 10}, {kDetune, 11}, {kWidth, 92}, {kAtk, 700}, {kRel, 2800},
                     {kLrate, 0.18f}, {kLshape, "Drift"}, {kLMorph, 22}});
    program("PAD Warm Drawbars", {{kOut, -1.5f}, {kSpA, "Organ"}, {kSpB, "Saw"}, {kMorph, 22}, {kTilt, -26},
                     {kCut, 2600}, {kLowCut, 60}, {kDrift, 12}, {kDRate, 0.12f}, {kDamp, 6}, {kDetune, 9},
                     {kWidth, 70}, {kAtk, 420}, {kRel, 1800}, {kVel, 50}});
    program("PAD Ice Field", {{kOut, -1.5f}, {kSpA, "Odd"}, {kSpB, "Glass"}, {kMorph, 55}, {kTilt, 14},
                     {kStretch, 12}, {kCut, 9000}, {kEmph, 30}, {kNoise, 12}, {kDrift, 34}, {kDRate, 0.45f},
                     {kShimmer, 52}, {kSRate, 5.0f}, {kBloom, 30}, {kDamp, 14}, {kWidth, 100}, {kAtk, 1100},
                     {kRel, 3600}, {kVel, 35}});
    program("PAD Breathing Air", {{kOut, 1.5f}, {kSpA, "Hollow"}, {kSpB, "Organ"}, {kMorph, 40}, {kTilt, -18},
                     {kCut, 3200}, {kEmph, 26}, {kNoise, 22}, {kDrift, 20}, {kDRate, 0.1f}, {kShimmer, 24},
                     {kSRate, 0.8f}, {kBloom, 55}, {kDamp, 9}, {kDetune, 6}, {kWidth, 80}, {kAtk, 1600},
                     {kRel, 4200}, {kLsync, "On"}, {kLdiv, "1/1"}, {kLshape, "Triangle"}, {kLCut, 24}});
    program("PAD Deep Velvet", {{kOut, 0.5f}, {kSpA, "Sub"}, {kSpB, "Saw"}, {kMorph, 48}, {kTilt, -34},
                     {kCut, 1700}, {kParts, 16}, {kDrift, 14}, {kDamp, 5}, {kDetune, 8}, {kWidth, 66},
                     {kAtk, 800}, {kRel, 3000}, {kTrans, -12}, {kVel, 45}});
    program("PAD Upper Air", {{kOut, -1.5f}, {kSpA, "Even"}, {kSpB, "Comb"}, {kMorph, 35}, {kTilt, 22},
                     {kLowCut, 240}, {kCut, 11000}, {kEmph, 20}, {kDrift, 28}, {kDRate, 0.5f}, {kShimmer, 46},
                     {kSRate, 6.5f}, {kBloom, 40}, {kDamp, 16}, {kWidth, 96}, {kAtk, 1200}, {kRel, 3400},
                     {kTrans, 12}, {kVel, 30}});
    program("PAD Tilted Light", {{kOut, -1}, {kSpA, "Saw"}, {kSpB, "Glass"}, {kMorph, 50}, {kCut, 4200},
                     {kEmph, 34}, {kDrift, 22}, {kShimmer, 28}, {kBloom, 50}, {kDamp, 11}, {kDetune, 10},
                     {kWidth, 88}, {kAtk, 650}, {kRel, 2600}, {kMAtk, 3000}, {kMSus, 100}, {kEnvEmph, 40},
                     {kEnvCut, 30}});
    program("PAD Falling Bloom", {{kOut, 5}, {kSpA, "Bell"}, {kSpB, "Organ"}, {kMorph, 55}, {kStretch, 8},
                     {kCut, 5000}, {kDrift, 24}, {kShimmer, 20}, {kBloom, -70}, {kDamp, 13}, {kDetune, 7},
                     {kWidth, 82}, {kAtk, 300}, {kRel, 3800}, {kVel, 50}});
    program("PAD Soft Engine", {{kOut, -1}, {kSpA, "Square"}, {kSpB, "Organ"}, {kMorph, 44}, {kTilt, -22},
                     {kOddEven, -14}, {kCut, 2900}, {kDrift, 16}, {kDRate, 0.2f}, {kDamp, 7}, {kDetune, 13},
                     {kWidth, 74}, {kAtk, 520}, {kRel, 2200}, {kLrate, 0.3f}, {kLshape, "Sine"}, {kLCut, 18}});
    program("PAD Still Water", {{kSpA, "Sub"}, {kSpB, "Hollow"}, {kMorph, 62}, {kTilt, -16},
                     {kCut, 2200}, {kEmph, 24}, {kNoise, 8}, {kDrift, 19}, {kDRate, 0.08f}, {kBloom, 62},
                     {kDamp, 6}, {kWidth, 70}, {kAtk, 2000}, {kRel, 5000}, {kVel, 30}});
    program("PAD Wide Comb", {{kOut, -1}, {kSpA, "Comb"}, {kSpB, "Glass"}, {kMorph, 38}, {kCut, 6500},
                     {kEmph, 28}, {kDrift, 31}, {kDRate, 0.6f}, {kShimmer, 38}, {kSRate, 3.4f}, {kBloom, 38},
                     {kDamp, 12}, {kDetune, 14}, {kWidth, 100}, {kAtk, 760}, {kRel, 3000}});
    program("PAD Harmonic Haze", {{kOut, -0.5f}, {kSpA, "Random"}, {kSeed, 7}, {kSpB, "Organ"}, {kMorph, 52},
                     {kTilt, -10}, {kCut, 4400}, {kNoise, 16}, {kDrift, 27}, {kShimmer, 34}, {kSRate, 1.1f},
                     {kBloom, 48}, {kDamp, 10}, {kWidth, 86}, {kAtk, 1000}, {kRel, 3400}});
    program("PAD Night Organ", {{kOut, -1.5f}, {kSpA, "Organ"}, {kSpB, "Sub"}, {kMorph, 28}, {kTilt, -30},
                     {kLowCut, 40}, {kCut, 2000}, {kDrift, 11}, {kDamp, 4}, {kDetune, 12}, {kWidth, 64},
                     {kAtk, 340}, {kRel, 1600}, {kTrans, -5}, {kVel, 55}});
    program("PAD Rising Veil", {{kOut, 0.5f}, {kSpA, "Hollow"}, {kSpB, "Even"}, {kMorph, 46}, {kStretch, 6},
                     {kCut, 5600}, {kEmph, 32}, {kDrift, 25}, {kShimmer, 30}, {kBloom, 90}, {kDamp, 9},
                     {kDetune, 9}, {kWidth, 90}, {kAtk, 1800}, {kRel, 4400}, {kMAtk, 4000}, {kMSus, 100},
                     {kEnvMorph, 45}});
    program("PAD Two Spectra", {{kSpA, "Saw"}, {kSpB, "Bell"}, {kMorph, 50}, {kCut, 4800},
                     {kDrift, 21}, {kShimmer, 26}, {kBloom, 36}, {kDamp, 12}, {kDetune, 8}, {kWidth, 84},
                     {kAtk, 880}, {kRel, 3000}, {kLsync, "On"}, {kLdiv, "2/1"}, {kLshape, "Triangle"},
                     {kLMorph, 48}});
    program("PAD Low Shimmer", {{kOut, 0.5f}, {kSpA, "Sub"}, {kSpB, "Glass"}, {kMorph, 40}, {kTilt, -24},
                     {kCut, 2400}, {kEmph, 22}, {kDrift, 17}, {kShimmer, 48}, {kSRate, 0.6f}, {kBloom, 52},
                     {kDamp, 8}, {kWidth, 76}, {kAtk, 1300}, {kRel, 3600}, {kTrans, -7}});

    // -------------------------------------------------------------------------------- ORGAN
    // Drawbar sets, held and steady: Damping near nothing so a key sounds as long as it is down,
    // short attacks and releases, and Detune for the beating that makes an organ breathe.
    program("ORGAN Full Drawbars", {{kOut, -2}, {kSpA, "Organ"}, {kCut, 7000}, {kDamp, 0}, {kDetune, 5},
                     {kWidth, 55}, {kAtk, 6}, {kRel, 140}, {kVel, 20}});
    program("ORGAN Soft Flutes", {{kOut, -0.5f}, {kSpA, "Organ"}, {kSpB, "Sub"}, {kMorph, 45}, {kTilt, -20},
                     {kCut, 3000}, {kDamp, 0}, {kDetune, 4}, {kWidth, 60}, {kAtk, 18}, {kRel, 200}, {kVel, 25}});
    program("ORGAN Beating Pipes", {{kOut, -3}, {kSpA, "Organ"}, {kCut, 6000}, {kDamp, 0}, {kDrift, 9},
                     {kDRate, 0.35f}, {kDetune, 22}, {kWidth, 72}, {kAtk, 10}, {kRel, 180}, {kVel, 25}});
    program("ORGAN Odd Pipes", {{kOut, -1.5f}, {kSpA, "Odd"}, {kSpB, "Organ"}, {kMorph, 35}, {kOddEven, 40},
                     {kCut, 5000}, {kDamp, 0}, {kDetune, 8}, {kWidth, 62}, {kAtk, 12}, {kRel, 160}});
    program("ORGAN Reed Stop", {{kOut, -1.5f}, {kSpA, "Saw"}, {kSpB, "Organ"}, {kMorph, 30}, {kTilt, 10},
                     {kCut, 8000}, {kEmph, 26}, {kDamp, 0}, {kDetune, 6}, {kWidth, 50}, {kAtk, 8}, {kRel, 120},
                     {kVel, 35}});
    program("ORGAN Hollow Stop", {{kOut, -1}, {kSpA, "Hollow"}, {kCut, 4500}, {kDamp, 0}, {kDetune, 7},
                     {kWidth, 58}, {kAtk, 14}, {kRel, 170}});
    program("ORGAN Church Air", {{kOut, -2.5f}, {kSpA, "Organ"}, {kSpB, "Even"}, {kMorph, 25}, {kTilt, -14},
                     {kCut, 4000}, {kNoise, 14}, {kDamp, 0}, {kDrift, 7}, {kDetune, 10}, {kWidth, 80},
                     {kAtk, 40}, {kRel, 420}, {kVel, 25}});
    program("ORGAN Tremulant", {{kOut, -1}, {kSpA, "Organ"}, {kCut, 5500}, {kDamp, 0}, {kDetune, 6},
                     {kWidth, 66}, {kAtk, 10}, {kRel, 180}, {kLrate, 5.2f}, {kLshape, "Sine"}, {kLPitch, 0.14f},
                     {kLCut, 14}});
    program("ORGAN Percussive", {{kOut, 2.5f}, {kSpA, "Organ"}, {kCut, 7500}, {kDamp, 18}, {kDetune, 4},
                     {kWidth, 54}, {kAtk, 3}, {kDec, 420}, {kSus, 72}, {kRel, 120}, {kVel, 55}});
    program("ORGAN Sub Pedal", {{kOut, 1}, {kSpA, "Sub"}, {kSpB, "Organ"}, {kMorph, 25}, {kParts, 10},
                     {kTilt, -30}, {kCut, 1400}, {kDamp, 0}, {kDetune, 3}, {kWidth, 34}, {kAtk, 12},
                     {kRel, 220}, {kTrans, -12}});
    program("ORGAN Bright Sixteen", {{kOut, -3}, {kSpA, "Organ"}, {kTilt, 26}, {kCut, 12000}, {kDamp, 0},
                     {kDetune, 9}, {kWidth, 68}, {kAtk, 6}, {kRel, 130}, {kVel, 40}});
    program("ORGAN Drifting Tines", {{kOut, -2}, {kSpA, "Organ"}, {kSpB, "Bell"}, {kMorph, 32},
                     {kStretch, 10}, {kCut, 6500}, {kDamp, 6}, {kDrift, 16}, {kDRate, 0.8f}, {kShimmer, 18},
                     {kDetune, 12}, {kWidth, 74}, {kAtk, 16}, {kRel, 300}});

    // --------------------------------------------------------------------------------- BELL
    // Stretch pulls the partials off the harmonics, Damping takes the top down first, and the amp
    // envelope has no sustain: struck, then ringing out. Bloom gives a bell that opens upwards.
    program("BELL Struck Glass", {{kOut, 2}, {kSpA, "Bell"}, {kSpB, "Glass"}, {kMorph, 35}, {kStretch, 42},
                     {kCut, 9000}, {kDamp, 52}, {kWidth, 70}, {kAtk, 1}, {kDec, 4200}, {kSus, 0}, {kRel, 2600},
                     {kVel, 75}});
    program("BELL Blooming Bell", {{kOut, 2}, {kSpA, "Bell"}, {kStretch, 55}, {kCut, 11000}, {kDrift, 10},
                     {kShimmer, 22}, {kSRate, 3.0f}, {kBloom, 42}, {kDamp, 44}, {kWidth, 86}, {kAtk, 2},
                     {kDec, 6000}, {kSus, 0}, {kRel, 4000}, {kVel, 70}});
    program("BELL Temple", {{kOut, 1}, {kSpA, "Bell"}, {kSpB, "Odd"}, {kMorph, 28}, {kStretch, 64},
                     {kCut, 7000}, {kLowCut, 70}, {kDamp, 38}, {kDetune, 16}, {kWidth, 78}, {kAtk, 1},
                     {kDec, 8000}, {kSus, 0}, {kRel, 5200}, {kVel, 80}});
    program("BELL Tubular", {{kOut, 1.5f}, {kSpA, "Odd"}, {kSpB, "Bell"}, {kMorph, 45}, {kStretch, 30},
                     {kOddEven, 30}, {kCut, 8000}, {kDamp, 46}, {kWidth, 64}, {kAtk, 1}, {kDec, 5000},
                     {kSus, 0}, {kRel, 3000}, {kVel, 85}});
    program("BELL Soft Carillon", {{kOut, 1.5f}, {kSpA, "Bell"}, {kSpB, "Organ"}, {kMorph, 40},
                     {kStretch, 36}, {kTilt, -14}, {kCut, 5000}, {kDamp, 40}, {kDrift, 12}, {kWidth, 72},
                     {kAtk, 4}, {kDec, 3600}, {kSus, 0}, {kRel, 2400}, {kVel, 60}});
    program("BELL Metal Shell", {{kOut, 2}, {kSpA, "Comb"}, {kSpB, "Bell"}, {kMorph, 50},
                     {kStretch, 72}, {kTilt, 16}, {kCut, 12000}, {kEmph, 24}, {kDamp, 56}, {kDetune, 24},
                     {kWidth, 90}, {kAtk, 1}, {kDec, 5600}, {kSus, 0}, {kRel, 3400}, {kVel, 85}});
    program("BELL Ice Bell", {{kOut, 1}, {kSpA, "Glass"}, {kStretch, 48}, {kTilt, 20}, {kLowCut, 180},
                     {kCut, 14000}, {kShimmer, 36}, {kSRate, 7.0f}, {kDamp, 50}, {kWidth, 94}, {kAtk, 1},
                     {kDec, 4000}, {kSus, 0}, {kRel, 2800}, {kVel, 70}});
    program("BELL Low Gong", {{kOut, 1}, {kSpA, "Bell"}, {kSpB, "Sub"}, {kMorph, 30}, {kStretch, 58},
                     {kTilt, -22}, {kCut, 3400}, {kDamp, 30}, {kDrift, 18}, {kDetune, 30}, {kWidth, 80},
                     {kAtk, 6}, {kDec, 10000}, {kSus, 0}, {kRel, 7000}, {kTrans, -12}, {kVel, 80}});
    program("BELL Sine Drop", {{kOut, 4}, {kSpA, "Sub"}, {kParts, 8}, {kStretch, 20}, {kCut, 6000},
                     {kDamp, 48}, {kWidth, 40}, {kAtk, 1}, {kDec, 1600}, {kSus, 0}, {kRel, 900}, {kVel, 70}});
    program("BELL Reverse Bloom", {{kOut, 2.5f}, {kSpA, "Bell"}, {kSpB, "Glass"}, {kMorph, 45}, {kStretch, 44},
                     {kCut, 9000}, {kBloom, -42}, {kDamp, 14}, {kWidth, 82}, {kAtk, 3}, {kDec, 7000},
                     {kSus, 46}, {kRel, 4000}, {kVel, 65}});
    program("BELL Detuned Pair", {{kOut, 1.5f}, {kSpA, "Bell"}, {kStretch, 38}, {kCut, 8000}, {kDamp, 42},
                     {kDetune, 42}, {kWidth, 100}, {kAtk, 1}, {kDec, 5200}, {kSus, 0}, {kRel, 3200},
                     {kVel, 80}});
    program("BELL Singing Rim", {{kOut, -1.5f}, {kSpA, "Bell"}, {kSpB, "Even"}, {kMorph, 38}, {kStretch, 50},
                     {kCut, 10000}, {kEmph, 30}, {kDrift, 22}, {kShimmer, 28}, {kDamp, 20}, {kWidth, 88},
                     {kAtk, 160}, {kDec, 9000}, {kSus, 26}, {kRel, 5000}, {kVel, 55}});
    program("BELL Hammer Struck", {{kOut, 3.5f}, {kSpA, "Saw"}, {kSpB, "Bell"}, {kMorph, 62}, {kStretch, 26},
                     {kTilt, 12}, {kCut, 10000}, {kDamp, 64}, {kNoise, 10}, {kWidth, 58}, {kAtk, 1},
                     {kDec, 2400}, {kSus, 0}, {kRel, 1400}, {kVel, 90}});

    // -------------------------------------------------------------------------------- CHIME
    // Short, high and bright: few partials, stretched a little, Damping hard, and Bloom so the
    // sparkle arrives after the strike rather than with it.
    program("CHIME Sparkle", {{kOut, 5}, {kSpA, "Glass"}, {kParts, 16}, {kTilt, 24}, {kStretch, 18},
                     {kLowCut, 300}, {kCut, 13000}, {kShimmer, 40}, {kSRate, 9.0f}, {kBloom, 30}, {kDamp, 62},
                     {kWidth, 92}, {kAtk, 1}, {kDec, 1800}, {kSus, 0}, {kRel, 1200}, {kTrans, 12}, {kVel, 70}});
    program("CHIME Music Box", {{kOut, 3.5f}, {kSpA, "Bell"}, {kSpB, "Odd"}, {kMorph, 30}, {kParts, 14},
                     {kStretch, 24}, {kCut, 9000}, {kDamp, 70}, {kWidth, 60}, {kAtk, 1}, {kDec, 1400},
                     {kSus, 0}, {kRel, 800}, {kTrans, 12}, {kVel, 85}});
    program("CHIME Toy Piano", {{kOut, 6}, {kSpA, "Comb"}, {kSpB, "Bell"}, {kMorph, 40}, {kParts, 12},
                     {kStretch, 32}, {kTilt, 10}, {kCut, 11000}, {kNoise, 12}, {kDamp, 74}, {kWidth, 50},
                     {kAtk, 1}, {kDec, 900}, {kSus, 0}, {kRel, 500}, {kVel, 90}});
    program("CHIME Wind Bells", {{kOut, 2}, {kSpA, "Glass"}, {kSpB, "Comb"}, {kMorph, 45}, {kStretch, 40},
                     {kLowCut, 240}, {kCut, 12000}, {kDrift, 28}, {kDRate, 1.4f}, {kShimmer, 46}, {kSRate, 5.0f},
                     {kDamp, 58}, {kDetune, 20}, {kWidth, 100}, {kAtk, 2}, {kDec, 2600}, {kSus, 0},
                     {kRel, 1800}, {kTrans, 7}});
    program("CHIME Celeste", {{kOut, 3.5f}, {kSpA, "Even"}, {kSpB, "Bell"}, {kMorph, 35}, {kParts, 16},
                     {kStretch, 14}, {kCut, 10000}, {kDamp, 64}, {kDetune, 8}, {kWidth, 70}, {kAtk, 2},
                     {kDec, 2000}, {kSus, 0}, {kRel, 1300}, {kTrans, 12}, {kVel, 65}});
    program("CHIME Late Sparkle", {{kOut, 6}, {kSpA, "Sub"}, {kSpB, "Glass"}, {kMorph, 70}, {kTilt, 18},
                     {kCut, 14000}, {kBloom, 58}, {kShimmer, 50}, {kSRate, 11.0f}, {kDamp, 46}, {kWidth, 96},
                     {kAtk, 1}, {kDec, 3400}, {kSus, 0}, {kRel, 2200}, {kVel, 60}});
    program("CHIME Struck Pipe", {{kOut, 5}, {kSpA, "Odd"}, {kParts, 12}, {kStretch, 22}, {kOddEven, 50},
                     {kCut, 9000}, {kDamp, 66}, {kWidth, 54}, {kAtk, 1}, {kDec, 1100}, {kSus, 0}, {kRel, 700},
                     {kVel, 90}});
    program("CHIME Frost", {{kOut, 2}, {kSpA, "Random"}, {kSeed, 19}, {kSpB, "Glass"}, {kMorph, 50},
                     {kTilt, 22}, {kLowCut, 400}, {kCut, 15000}, {kNoise, 18}, {kShimmer, 56}, {kSRate, 13.0f},
                     {kDamp, 60}, {kWidth, 100}, {kAtk, 1}, {kDec, 1600}, {kSus, 0}, {kRel, 1100},
                     {kTrans, 12}, {kVel, 55}});
    program("CHIME Kalimba", {{kOut, 5.5f}, {kSpA, "Hollow"}, {kSpB, "Bell"}, {kMorph, 36}, {kParts, 10},
                     {kStretch, 28}, {kCut, 7000}, {kDamp, 72}, {kDrift, 14}, {kWidth, 48}, {kAtk, 1},
                     {kDec, 1000}, {kSus, 0}, {kRel, 600}, {kVel, 85}});
    program("CHIME Soft Tine", {{kOut, 3}, {kSpA, "Sub"}, {kSpB, "Bell"}, {kMorph, 55}, {kParts, 12},
                     {kStretch, 16}, {kTilt, -8}, {kCut, 6000}, {kDamp, 56}, {kShimmer, 20}, {kWidth, 64},
                     {kAtk, 3}, {kDec, 2200}, {kSus, 0}, {kRel, 1400}, {kVel, 70}});

    // -------------------------------------------------------------------------------- DRONE
    // Held for as long as the key is: no decay, no damping, and the movement comes from the
    // filter and the LFO turning the spectrum over, slowly.
    program("DRONE Moving Filter", {{kOut, -2}, {kSpA, "Saw"}, {kSpB, "Comb"}, {kMorph, 40}, {kCut, 1200},
                     {kEmph, 58}, {kDamp, 0}, {kDrift, 16}, {kDetune, 10}, {kWidth, 80}, {kAtk, 600},
                     {kRel, 2600}, {kLrate, 0.09f}, {kLshape, "Triangle"}, {kLCut, 70}, {kVel, 25}});
    program("DRONE Turning Comb", {{kOut, -1}, {kSpA, "Comb"}, {kSpB, "Hollow"}, {kMorph, 50},
                     {kCut, 4000}, {kEmph, 40}, {kDamp, 0}, {kDrift, 24}, {kShimmer, 26}, {kWidth, 92},
                     {kAtk, 900}, {kRel, 3200}, {kLrate, 0.06f}, {kLshape, "Drift"}, {kLMorph, 70},
                     {kLCut, 40}});
    program("DRONE Deep Hold", {{kSpA, "Sub"}, {kSpB, "Saw"}, {kMorph, 32}, {kParts, 14},
                     {kTilt, -30}, {kLowCut, 30}, {kCut, 1600}, {kDamp, 0}, {kDrift, 12}, {kDetune, 14},
                     {kWidth, 60}, {kAtk, 1200}, {kRel, 4000}, {kTrans, -12}, {kVel, 20}});
    program("DRONE Slow Sweep", {{kOut, -2.5f}, {kSpA, "Saw"}, {kCut, 900}, {kEmph, 70}, {kDamp, 0},
                     {kWidth, 72}, {kAtk, 400}, {kRel, 2200}, {kMAtk, 6000}, {kMDec, 9000}, {kMSus, 100},
                     {kEnvCut, 80}, {kEnvEmph, -30}, {kVel, 20}});
    program("DRONE Rising Partials", {{kOut, 0.5f}, {kSpA, "Odd"}, {kSpB, "Glass"}, {kMorph, 46}, {kCut, 6000},
                     {kBloom, 100}, {kDamp, 0}, {kDrift, 20}, {kShimmer, 32}, {kWidth, 88}, {kAtk, 2400},
                     {kRel, 5000}, {kVel, 20}});
    program("DRONE Falling Partials", {{kOut, 1}, {kSpA, "Glass"}, {kSpB, "Sub"}, {kMorph, 40},
                     {kCut, 5000}, {kBloom, -62}, {kDamp, 0}, {kDrift, 22}, {kWidth, 84}, {kAtk, 1600},
                     {kRel, 4600}, {kVel, 20}});
    program("DRONE Beat Field", {{kOut, -2}, {kSpA, "Organ"}, {kSpB, "Even"}, {kMorph, 40}, {kCut, 3000},
                     {kDamp, 0}, {kDrift, 10}, {kDetune, 58}, {kWidth, 100}, {kAtk, 800}, {kRel, 3000},
                     {kVel, 20}});
    program("DRONE Tape Organ", {{kOut, -2}, {kSpA, "Organ"}, {kSpB, "Hollow"}, {kMorph, 36}, {kTilt, -22},
                     {kCut, 2400}, {kNoise, 20}, {kDamp, 0}, {kDrift, 30}, {kDRate, 0.3f}, {kDetune, 18},
                     {kWidth, 70}, {kAtk, 500}, {kRel, 2000}, {kLrate, 0.5f}, {kLshape, "Drift"},
                     {kLPitch, 0.1f}, {kVel, 25}});
    program("DRONE Synced Sweep", {{kOut, -2.5f}, {kSpA, "Square"}, {kSpB, "Comb"}, {kMorph, 44}, {kCut, 1400},
                     {kEmph, 62}, {kDamp, 0}, {kDrift, 14}, {kWidth, 78}, {kAtk, 300}, {kRel, 1800},
                     {kLsync, "On"}, {kLdiv, "2/1"}, {kLshape, "Triangle"}, {kLCut, 78}, {kVel, 25}});
    program("DRONE Upper Hold", {{kOut, -2.5f}, {kSpA, "Even"}, {kSpB, "Odd"}, {kMorph, 50}, {kLowCut, 300},
                     {kCut, 9000}, {kEmph, 34}, {kDamp, 0}, {kDrift, 26}, {kShimmer, 40}, {kSRate, 4.0f},
                     {kWidth, 96}, {kAtk, 1000}, {kRel, 3400}, {kTrans, 12}, {kVel, 20}});
    program("DRONE Stretched Air", {{kOut, -1.5f}, {kSpA, "Hollow"}, {kStretch, 34}, {kCut, 5000},
                     {kEmph, 26}, {kNoise, 26}, {kDamp, 0}, {kDrift, 28}, {kWidth, 90}, {kAtk, 1400},
                     {kRel, 4000}, {kVel, 20}});
    program("DRONE Pressure Swell", {{kOut, -2}, {kSpA, "Saw"}, {kSpB, "Organ"}, {kMorph, 38}, {kCut, 1800},
                     {kEmph, 44}, {kDamp, 0}, {kDrift, 18}, {kDetune, 12}, {kWidth, 76}, {kAtk, 700},
                     {kRel, 2800}, {kMAtk, 2000}, {kMSus, 100}, {kEnvCut, 52}, {kVel, 20}});
    program("DRONE Glass Wall", {{kOut, -2}, {kSpA, "Glass"}, {kSpB, "Comb"}, {kMorph, 34}, {kCut, 7000},
                     {kEmph, 30}, {kDamp, 0}, {kDrift, 32}, {kDRate, 0.7f}, {kShimmer, 44}, {kSRate, 2.2f},
                     {kDetune, 26}, {kWidth, 100}, {kAtk, 1100}, {kRel, 3600}, {kVel, 20}});
    program("DRONE Low Beating", {{kOut, -1}, {kSpA, "Sub"}, {kSpB, "Odd"}, {kMorph, 44}, {kParts, 12},
                     {kTilt, -26}, {kCut, 1300}, {kDamp, 0}, {kDetune, 46}, {kWidth, 86}, {kAtk, 900},
                     {kRel, 3000}, {kTrans, -7}, {kVel, 20}});

    // --------------------------------------------------------------------------------- KEYS
    // Struck and let go: a short attack, a decay that leaves a little sustain, and enough Damping
    // that the top of the spectrum fades before the bottom, the way a struck body does.
    program("KEYS Electric Tine", {{kOut, 4}, {kSpA, "Bell"}, {kSpB, "Organ"}, {kMorph, 50},
                     {kStretch, 16}, {kCut, 7000}, {kDamp, 46}, {kWidth, 60}, {kAtk, 2}, {kDec, 1800},
                     {kSus, 14}, {kRel, 700}, {kVel, 85}});
    program("KEYS Soft EP", {{kOut, 4}, {kSpA, "Sub"}, {kSpB, "Bell"}, {kMorph, 44}, {kStretch, 12},
                     {kTilt, -10}, {kCut, 4500}, {kDamp, 42}, {kDetune, 6}, {kWidth, 66}, {kAtk, 3},
                     {kDec, 2400}, {kSus, 18}, {kRel, 900}, {kVel, 75}});
    program("KEYS Snap Pluck", {{kOut, 7}, {kSpA, "Square"}, {kSpB, "Comb"}, {kMorph, 40}, {kTilt, 16},
                     {kCut, 9000}, {kEmph, 24}, {kDamp, 60}, {kWidth, 44}, {kAtk, 1}, {kDec, 500},
                     {kSus, 0}, {kRel, 240}, {kVel, 95}});
    program("KEYS Felt Piano", {{kOut, 3.5f}, {kSpA, "Saw"}, {kSpB, "Hollow"}, {kMorph, 55}, {kTilt, -24},
                     {kCut, 3200}, {kNoise, 10}, {kDamp, 50}, {kWidth, 56}, {kAtk, 2}, {kDec, 2800},
                     {kSus, 8}, {kRel, 1100}, {kVel, 80}});
    program("KEYS Glass Keys", {{kOut, 3}, {kSpA, "Glass"}, {kSpB, "Even"}, {kMorph, 35}, {kStretch, 20},
                     {kCut, 10000}, {kShimmer, 24}, {kDamp, 48}, {kDetune, 10}, {kWidth, 78}, {kAtk, 2},
                     {kDec, 2200}, {kSus, 12}, {kRel, 1000}, {kVel, 70}});
    program("KEYS Harp", {{kOut, 3.5f}, {kSpA, "Saw"}, {kSpB, "Odd"}, {kMorph, 45}, {kCut, 8000},
                     {kDamp, 58}, {kWidth, 70}, {kAtk, 1}, {kDec, 2000}, {kSus, 0}, {kRel, 1600},
                     {kVel, 90}});
    program("KEYS Drifting Keys", {{kOut, 2.5f}, {kSpA, "Bell"}, {kSpB, "Glass"}, {kMorph, 48}, {kStretch, 18},
                     {kCut, 6000}, {kDrift, 26}, {kDRate, 0.9f}, {kShimmer, 22}, {kDamp, 44}, {kWidth, 82},
                     {kAtk, 4}, {kDec, 2600}, {kSus, 16}, {kRel, 1200}, {kVel, 70}});
    program("KEYS Reed Bark", {{kOut, 5}, {kSpA, "Odd"}, {kSpB, "Saw"}, {kMorph, 38}, {kTilt, 12},
                     {kCut, 7500}, {kEmph, 28}, {kDamp, 52}, {kWidth, 50}, {kAtk, 1}, {kDec, 1500},
                     {kSus, 12}, {kRel, 600}, {kVel, 100}, {kMAtk, 1}, {kMDec, 180}, {kEnvCut, 36}});
    program("KEYS Marimba", {{kOut, 6.5f}, {kSpA, "Hollow"}, {kSpB, "Bell"}, {kMorph, 42}, {kParts, 12},
                     {kStretch, 26}, {kCut, 6000}, {kDamp, 72}, {kWidth, 54}, {kAtk, 1}, {kDec, 800},
                     {kSus, 0}, {kRel, 400}, {kVel, 90}});
    program("KEYS Bloom Keys", {{kOut, 3}, {kSpA, "Organ"}, {kSpB, "Glass"}, {kMorph, 52}, {kCut, 7000},
                     {kBloom, 26}, {kDamp, 36}, {kDrift, 14}, {kWidth, 76}, {kAtk, 6}, {kDec, 3000},
                     {kSus, 20}, {kRel, 1400}, {kVel, 70}});
    program("KEYS Stacked Fifth", {{kOut, 3}, {kSpA, "Comb"}, {kSpB, "Organ"}, {kMorph, 36}, {kCut, 6500},
                     {kDamp, 46}, {kDetune, 14}, {kWidth, 72}, {kAtk, 2}, {kDec, 2200}, {kSus, 14},
                     {kRel, 900}, {kVel, 80}});
    program("KEYS Dark Tine", {{kOut, 4}, {kSpA, "Sub"}, {kSpB, "Comb"}, {kMorph, 48}, {kTilt, -28},
                     {kCut, 2600}, {kDamp, 40}, {kDrift, 10}, {kWidth, 58}, {kAtk, 3}, {kDec, 2600},
                     {kSus, 16}, {kRel, 1000}, {kTrans, -5}, {kVel, 80}});

    // --------------------------------------------------------------------------------- BASS
    // Few partials, the low end kept, and a Damping that pulls the top down fast so the note sits
    // under a track instead of on top of it.
    program("BASS Sine Sub", {{kOut, 5.5f}, {kSpA, "Sub"}, {kParts, 6}, {kTilt, -20}, {kCut, 900},
                     {kDamp, 30}, {kWidth, 0}, {kAtk, 4}, {kDec, 1200}, {kSus, 72}, {kRel, 200},
                     {kVmode, "Mono"}, {kTrans, -12}, {kVel, 60}});
    program("BASS Saw Weight", {{kOut, 7.5f}, {kSpA, "Saw"}, {kParts, 14}, {kTilt, -18}, {kCut, 1800},
                     {kEmph, 26}, {kDamp, 44}, {kWidth, 20}, {kAtk, 2}, {kDec, 900}, {kSus, 56},
                     {kRel, 180}, {kVmode, "Mono"}, {kTrans, -12}, {kVel, 70}});
    program("BASS Hollow Round", {{kOut, 6.5f}, {kSpA, "Hollow"}, {kSpB, "Sub"}, {kMorph, 40},
                     {kParts, 10}, {kTilt, -24}, {kCut, 1300}, {kDamp, 36}, {kWidth, 14}, {kAtk, 3},
                     {kDec, 1100}, {kSus, 60}, {kRel, 220}, {kVmode, "Mono"}, {kTrans, -12}});
    program("BASS Odd Reed", {{kOut, 8}, {kSpA, "Odd"}, {kSpB, "Square"}, {kMorph, 35}, {kParts, 16},
                     {kOddEven, 36}, {kCut, 2200}, {kEmph, 34}, {kDamp, 50}, {kWidth, 18}, {kAtk, 2},
                     {kDec, 700}, {kSus, 48}, {kRel, 160}, {kVmode, "Mono"}, {kGlide, 40}, {kTrans, -12}});
    program("BASS Growl", {{kOut, 7.5f}, {kSpA, "Saw"}, {kSpB, "Comb"}, {kMorph, 44}, {kTilt, -10},
                     {kCut, 1600}, {kEmph, 48}, {kDamp, 40}, {kDetune, 16}, {kWidth, 24}, {kAtk, 2},
                     {kDec, 800}, {kSus, 54}, {kRel, 170}, {kVmode, "Mono"}, {kTrans, -12},
                     {kLrate, 5.5f}, {kLshape, "Triangle"}, {kLCut, 26}});
    program("BASS Pluck Low", {{kOut, 10}, {kSpA, "Saw"}, {kSpB, "Bell"}, {kMorph, 30}, {kParts, 12},
                     {kCut, 2600}, {kDamp, 70}, {kWidth, 16}, {kAtk, 1}, {kDec, 420}, {kSus, 0},
                     {kRel, 200}, {kVmode, "Mono"}, {kTrans, -12}, {kVel, 90}});
    program("BASS Drifting Sub", {{kOut, 5.5f}, {kSpA, "Sub"}, {kSpB, "Saw"}, {kMorph, 28}, {kParts, 8},
                     {kTilt, -22}, {kCut, 1000}, {kDamp, 28}, {kDrift, 20}, {kDRate, 0.25f}, {kDetune, 9},
                     {kWidth, 26}, {kAtk, 6}, {kDec, 1400}, {kSus, 68}, {kRel, 300}, {kVmode, "Mono"},
                     {kTrans, -12}});
    program("BASS Square Fat", {{kOut, 7.5f}, {kSpA, "Square"}, {kParts, 16}, {kTilt, -14}, {kCut, 1900},
                     {kEmph, 30}, {kDamp, 46}, {kDetune, 11}, {kWidth, 22}, {kAtk, 2}, {kDec, 850},
                     {kSus, 58}, {kRel, 190}, {kVmode, "Mono"}, {kTrans, -12}});
    program("BASS Env Sweep", {{kOut, 8.5f}, {kSpA, "Saw"}, {kParts, 20}, {kCut, 700}, {kEmph, 56},
                     {kDamp, 38}, {kWidth, 18}, {kAtk, 2}, {kDec, 700}, {kSus, 44}, {kRel, 170},
                     {kMAtk, 1}, {kMDec, 400}, {kEnvCut, 62}, {kVmode, "Mono"}, {kTrans, -12}, {kVel, 85}});
    program("BASS Comb Edge", {{kOut, 8}, {kSpA, "Comb"}, {kSpB, "Saw"}, {kMorph, 50}, {kParts, 18},
                     {kCut, 2400}, {kEmph, 40}, {kDamp, 48}, {kWidth, 26}, {kAtk, 2}, {kDec, 750},
                     {kSus, 50}, {kRel, 180}, {kVmode, "Mono"}, {kTrans, -12}});
    program("BASS Soft Pad Low", {{kSpA, "Sub"}, {kSpB, "Organ"}, {kMorph, 36}, {kParts, 12},
                     {kTilt, -26}, {kCut, 1200}, {kDamp, 12}, {kDrift, 14}, {kDetune, 10}, {kWidth, 44},
                     {kAtk, 160}, {kDec, 2000}, {kSus, 80}, {kRel, 900}, {kTrans, -12}, {kVel, 45}});

    // --------------------------------------------------------------------------------- LEAD
    // One note at a time, with glide: Mono or Legato, enough Tilt and Emphasis to cut, and the
    // LFO on pitch or the filter for the top of a phrase.
    program("LEAD Glass Line", {{kOut, 4.5f}, {kSpA, "Glass"}, {kSpB, "Saw"}, {kMorph, 35}, {kTilt, 14},
                     {kCut, 8000}, {kEmph, 28}, {kDamp, 20}, {kWidth, 40}, {kAtk, 8}, {kDec, 900},
                     {kSus, 76}, {kRel, 320}, {kVmode, "Legato"}, {kGlide, 60}, {kVel, 60}});
    program("LEAD Square Reed", {{kOut, 4.5f}, {kSpA, "Square"}, {kSpB, "Odd"}, {kMorph, 30}, {kTilt, 8},
                     {kCut, 6000}, {kEmph, 38}, {kDamp, 24}, {kWidth, 34}, {kAtk, 10}, {kDec, 700},
                     {kSus, 80}, {kRel, 260}, {kVmode, "Mono"}, {kGlide, 45}, {kLrate, 5.0f},
                     {kLPitch, 0.2f}, {kVel, 55}});
    program("LEAD Sine Whistle", {{kOut, 2}, {kSpA, "Sub"}, {kParts, 6}, {kCut, 4000}, {kDamp, 10},
                     {kWidth, 28}, {kAtk, 24}, {kSus, 100}, {kRel, 300}, {kVmode, "Legato"}, {kGlide, 90},
                     {kTrans, 12}, {kLrate, 5.6f}, {kLPitch, 0.22f}, {kVel, 40}});
    program("LEAD Hollow Cry", {{kOut, 5}, {kSpA, "Hollow"}, {kSpB, "Glass"}, {kMorph, 45},
                     {kCut, 7000}, {kEmph, 42}, {kDamp, 18}, {kDrift, 12}, {kWidth, 46}, {kAtk, 30},
                     {kDec, 1200}, {kSus, 72}, {kRel, 420}, {kVmode, "Legato"}, {kGlide, 110},
                     {kMAtk, 220}, {kMSus, 60}, {kEnvEmph, 40}});
    program("LEAD Bright Saw", {{kOut, 3.5f}, {kSpA, "Saw"}, {kTilt, 28}, {kCut, 12000}, {kEmph, 24},
                     {kDamp, 16}, {kDetune, 12}, {kWidth, 50}, {kAtk, 6}, {kDec, 800}, {kSus, 84},
                     {kRel, 240}, {kVmode, "Mono"}, {kGlide, 30}, {kVel, 65}});
    program("LEAD Comb Edge", {{kOut, 4.5f}, {kSpA, "Comb"}, {kSpB, "Square"}, {kMorph, 40}, {kTilt, 10},
                     {kCut, 7000}, {kEmph, 48}, {kDamp, 22}, {kWidth, 38}, {kAtk, 8}, {kDec, 650},
                     {kSus, 78}, {kRel, 240}, {kVmode, "Mono"}, {kGlide, 50}, {kLsync, "On"},
                     {kLdiv, "1/8"}, {kLshape, "Square"}, {kLCut, 30}});
    program("LEAD Shimmer Lead", {{kOut, 5}, {kSpA, "Glass"}, {kSpB, "Even"}, {kMorph, 40}, {kTilt, 16},
                     {kCut, 10000}, {kShimmer, 36}, {kSRate, 6.0f}, {kDamp, 20}, {kDrift, 16}, {kWidth, 62},
                     {kAtk, 14}, {kDec, 1000}, {kSus, 74}, {kRel, 500}, {kVmode, "Legato"}, {kGlide, 70}});
    program("LEAD Odd Horn", {{kOut, 2}, {kSpA, "Odd"}, {kSpB, "Organ"}, {kMorph, 32}, {kOddEven, 44},
                     {kCut, 5500}, {kEmph, 34}, {kDamp, 14}, {kWidth, 36}, {kAtk, 40}, {kSus, 100},
                     {kRel, 300}, {kVmode, "Legato"}, {kGlide, 55}, {kVel, 50}});
    program("LEAD Soft Flute", {{kOut, 2.5f}, {kSpA, "Organ"}, {kSpB, "Sub"}, {kMorph, 50}, {kTilt, -12},
                     {kCut, 3400}, {kNoise, 16}, {kDamp, 10}, {kDrift, 10}, {kWidth, 42}, {kAtk, 60},
                     {kSus, 100}, {kRel, 340}, {kVmode, "Legato"}, {kGlide, 80}, {kLrate, 4.6f},
                     {kLPitch, 0.16f}, {kVel, 40}});
    program("LEAD Stretched Line", {{kOut, 5}, {kSpA, "Bell"}, {kSpB, "Saw"}, {kMorph, 55},
                     {kStretch, 30}, {kCut, 9000}, {kEmph, 26}, {kDamp, 26}, {kWidth, 54}, {kAtk, 6},
                     {kDec, 1100}, {kSus, 68}, {kRel, 400}, {kVmode, "Mono"}, {kGlide, 40}, {kVel, 70}});
    program("LEAD Pitched Drift", {{kOut, 5}, {kSpA, "Saw"}, {kSpB, "Hollow"}, {kMorph, 38}, {kTilt, 12},
                     {kCut, 7500}, {kEmph, 30}, {kDamp, 20}, {kDrift, 36}, {kDRate, 1.6f}, {kWidth, 58},
                     {kAtk, 10}, {kDec, 900}, {kSus, 76}, {kRel, 360}, {kVmode, "Legato"}, {kGlide, 120},
                     {kBend, 12}});

    // ------------------------------------------------------------------------------ TEXTURE
    // The set's own corner: seeded Random spectra, Shimmer and Drift turned up, air in the
    // Noise layer, nothing in tune with itself for long.
    program("TEXTURE Grain Field", {{kOut, -1}, {kSpA, "Random"}, {kSeed, 3}, {kSpB, "Hollow"},
                     {kMorph, 42}, {kCut, 6000}, {kNoise, 24}, {kDrift, 42}, {kDRate, 1.2f}, {kShimmer, 58},
                     {kSRate, 7.5f}, {kBloom, 34}, {kDamp, 16}, {kWidth, 100}, {kAtk, 900}, {kRel, 3000},
                     {kVel, 30}});
    program("TEXTURE Static Bloom", {{kOut, -0.5f}, {kSpA, "Random"}, {kSeed, 11}, {kSpB, "Comb"},
                     {kMorph, 45}, {kCut, 8000}, {kNoise, 34}, {kDrift, 30}, {kShimmer, 48}, {kSRate, 12.0f},
                     {kBloom, 68}, {kDamp, 18}, {kWidth, 96}, {kAtk, 1500}, {kRel, 4000}, {kVel, 25}});
    program("TEXTURE Shiver", {{kOut, -1.5f}, {kSpA, "Glass"}, {kSpB, "Random"}, {kSeed, 23}, {kMorph, 60},
                     {kTilt, 14}, {kLowCut, 200}, {kCut, 11000}, {kShimmer, 76}, {kSRate, 15.0f},
                     {kDrift, 36}, {kDamp, 22}, {kWidth, 100}, {kAtk, 700}, {kRel, 2600}, {kVel, 30}});
    program("TEXTURE Slow Wander", {{kSpA, "Hollow"}, {kSpB, "Random"}, {kSeed, 5},
                     {kMorph, 50}, {kCut, 4000}, {kNoise, 18}, {kDrift, 54}, {kDRate, 0.07f}, {kShimmer, 30},
                     {kSRate, 0.3f}, {kBloom, 44}, {kDamp, 12}, {kWidth, 92}, {kAtk, 2200}, {kRel, 5000},
                     {kVel, 25}});
    program("TEXTURE Metal Dust", {{kOut, 1}, {kSpA, "Comb"}, {kSpB, "Random"}, {kSeed, 29},
                     {kMorph, 55}, {kStretch, 46}, {kCut, 9000}, {kEmph, 30}, {kNoise, 28}, {kDrift, 44},
                     {kShimmer, 62}, {kSRate, 9.0f}, {kDamp, 30}, {kDetune, 34}, {kWidth, 100}, {kAtk, 400},
                     {kDec, 6000}, {kSus, 30}, {kRel, 3000}});
    program("TEXTURE Breath Bed", {{kOut, -0.5f}, {kSpA, "Sub"}, {kSpB, "Hollow"}, {kMorph, 55},
                     {kTilt, -20}, {kCut, 2600}, {kEmph, 28}, {kNoise, 46}, {kDrift, 26}, {kShimmer, 24},
                     {kBloom, 50}, {kDamp, 10}, {kWidth, 88}, {kAtk, 1800}, {kRel, 4600},
                     {kLrate, 0.12f}, {kLshape, "Drift"}, {kLCut, 34}, {kVel, 25}});
    program("TEXTURE Spectral Rain", {{kSpA, "Random"}, {kSeed, 17}, {kSpB, "Glass"},
                     {kMorph, 48}, {kTilt, 18}, {kLowCut, 320}, {kCut, 13000}, {kShimmer, 70},
                     {kSRate, 18.0f}, {kDrift, 32}, {kDamp, 44}, {kWidth, 100}, {kAtk, 2}, {kDec, 5000},
                     {kSus, 24}, {kRel, 2600}, {kVel, 50}});
    program("TEXTURE Cold Room", {{kOut, 3}, {kSpA, "Even"}, {kSpB, "Random"}, {kSeed, 13},
                     {kMorph, 42}, {kStretch, 22}, {kCut, 7000}, {kNoise, 22}, {kDrift, 38}, {kShimmer, 44},
                     {kBloom, -58}, {kDamp, 20}, {kDetune, 22}, {kWidth, 98}, {kAtk, 600}, {kRel, 3400}});
    program("TEXTURE Harmonic Dust", {{kOut, -1.5f}, {kSpA, "Odd"}, {kSpB, "Random"}, {kSeed, 31},
                     {kMorph, 65}, {kCut, 10000}, {kNoise, 30}, {kDrift, 48}, {kDRate, 2.4f},
                     {kShimmer, 54}, {kSRate, 11.0f}, {kDamp, 26}, {kWidth, 100}, {kAtk, 500}, {kRel, 2800},
                     {kVel, 30}});
    program("TEXTURE Tuning Drift", {{kOut, -2}, {kSpA, "Organ"}, {kSpB, "Saw"}, {kMorph, 40},
                     {kCut, 5000}, {kDrift, 86}, {kDRate, 0.18f}, {kDamp, 8}, {kDetune, 30}, {kWidth, 90},
                     {kAtk, 800}, {kRel, 3200}, {kVel, 25}});
    program("TEXTURE Comb Wash", {{kOut, -0.5f}, {kSpA, "Comb"}, {kSpB, "Even"}, {kMorph, 50}, {kCut, 6000},
                     {kEmph, 36}, {kNoise, 20}, {kDrift, 34}, {kShimmer, 50}, {kSRate, 4.4f}, {kBloom, 40},
                     {kDamp, 14}, {kWidth, 100}, {kAtk, 1000}, {kRel, 3600}, {kLrate, 0.2f},
                     {kLshape, "Drift"}, {kLMorph, 56}});
    program("TEXTURE Fading Stars", {{kOut, 6.5f}, {kSpA, "Glass"}, {kSpB, "Sub"}, {kMorph, 30},
                     {kLowCut, 260}, {kCut, 12000}, {kShimmer, 66}, {kSRate, 16.0f}, {kDrift, 40},
                     {kBloom, -44}, {kDamp, 34}, {kWidth, 100}, {kAtk, 300}, {kDec, 7000}, {kSus, 18},
                     {kRel, 4000}, {kTrans, 12}});
    program("TEXTURE Paper Organ", {{kOut, -2}, {kSpA, "Organ"}, {kSpB, "Random"}, {kSeed, 2},
                     {kMorph, 58}, {kTilt, -16}, {kCut, 3600}, {kNoise, 38}, {kDrift, 28}, {kShimmer, 36},
                     {kDamp, 10}, {kDetune, 16}, {kWidth, 86}, {kAtk, 500}, {kRel, 2400}, {kVel, 30}});
    program("TEXTURE Deep Current", {{kOut, 1.5f}, {kSpA, "Sub"}, {kSpB, "Comb"}, {kMorph, 52},
                     {kTilt, -22}, {kCut, 2000}, {kEmph, 40}, {kNoise, 24}, {kDrift, 46}, {kDRate, 0.1f},
                     {kShimmer, 32}, {kSRate, 0.5f}, {kBloom, 56}, {kDamp, 8}, {kWidth, 84}, {kAtk, 2600},
                     {kRel, 5000}, {kTrans, -12}, {kVel, 25}});

    // ----------------------------------------------------------------------------------- FX
    // The corners of the panel: Stretch at its limits, Bloom over six seconds, the LFO on the
    // morph at a tempo division, and spectra that no instrument has.
    program("FX Inharmonic Cloud", {{kOut, -0.5f}, {kSpA, "Random"}, {kSeed, 27}, {kSpB, "Bell"}, {kMorph, 50},
                     {kStretch, 100}, {kCut, 9000}, {kDrift, 60}, {kShimmer, 60}, {kBloom, 70}, {kDamp, 18},
                     {kDetune, 40}, {kWidth, 100}, {kAtk, 1200}, {kRel, 5000}, {kVel, 30}});
    program("FX Compressed Stack", {{kOut, -2}, {kSpA, "Saw"}, {kStretch, -100}, {kCut, 6000}, {kEmph, 40},
                     {kDrift, 30}, {kDamp, 16}, {kWidth, 76}, {kAtk, 300}, {kRel, 2400}, {kVel, 40}});
    program("FX Six Second Bloom", {{kOut, -1.5f}, {kSpA, "Sub"}, {kSpB, "Glass"}, {kMorph, 70}, {kCut, 10000},
                     {kBloom, 100}, {kDamp, 0}, {kDrift, 26}, {kShimmer, 40}, {kWidth, 100}, {kAtk, 20},
                     {kSus, 100}, {kRel, 6000}, {kVel, 20}});
    program("FX Morph Machine", {{kOut, -2}, {kSpA, "Square"}, {kSpB, "Comb"}, {kMorph, 50},
                     {kCut, 7000}, {kEmph, 34}, {kDamp, 12}, {kWidth, 84}, {kAtk, 100}, {kRel, 1600},
                     {kLsync, "On"}, {kLdiv, "1/4"}, {kLshape, "S&H"}, {kLMorph, 100}, {kLCut, 44}});
    program("FX Siren", {{kOut, 2.5f}, {kSpA, "Odd"}, {kSpB, "Saw"}, {kMorph, 40}, {kCut, 6000},
                     {kEmph, 52}, {kDamp, 10}, {kWidth, 60}, {kAtk, 60}, {kSus, 100}, {kRel, 800},
                     {kVmode, "Mono"}, {kLrate, 0.45f}, {kLshape, "Triangle"}, {kLPitch, 12}});
    program("FX Spectral Slip", {{kOut, -0.5f}, {kSpA, "Comb"}, {kSpB, "Random"}, {kSeed, 9}, {kMorph, 55},
                     {kStretch, 76}, {kCut, 8000}, {kDrift, 92}, {kDRate, 3.2f}, {kShimmer, 70},
                     {kSRate, 14.0f}, {kDamp, 24}, {kWidth, 100}, {kAtk, 200}, {kDec, 6000}, {kSus, 40},
                     {kRel, 3000}});
    program("FX Dropping Spectrum", {{kOut, -2.5f}, {kSpA, "Glass"}, {kSpB, "Sub"}, {kMorph, 40},
                     {kCut, 12000}, {kDamp, 0}, {kWidth, 80}, {kAtk, 10}, {kSus, 100}, {kRel, 1200},
                     {kMAtk, 1}, {kMDec, 4000}, {kMSus, 0}, {kEnvCut, -90}, {kVel, 40}});
    program("FX Beating Wall", {{kOut, -2.5f}, {kSpA, "Organ"}, {kSpB, "Odd"}, {kMorph, 50}, {kCut, 5000},
                     {kDamp, 0}, {kDetune, 100}, {kWidth, 100}, {kAtk, 400}, {kSus, 100}, {kRel, 2000},
                     {kVel, 25}});
    program("FX Noise Organ", {{kOut, -6.5f}, {kSpA, "Hollow"}, {kSpB, "Random"}, {kSeed, 15}, {kMorph, 62},
                     {kCut, 5000}, {kEmph, 44}, {kNoise, 100}, {kDamp, 6}, {kDrift, 40}, {kWidth, 90},
                     {kAtk, 300}, {kSus, 100}, {kRel, 1800}, {kVel, 25}});
    program("FX Four Partials", {{kOut, -2}, {kSpA, "Comb"}, {kParts, 4}, {kStretch, 88}, {kCut, 9000},
                     {kDrift, 50}, {kShimmer, 44}, {kDamp, 10}, {kDetune, 50}, {kWidth, 100}, {kAtk, 400},
                     {kSus, 100}, {kRel, 2600}, {kVel, 30}});
    program("FX Shepard Drift", {{kOut, -2.5f}, {kSpA, "Saw"}, {kSpB, "Even"}, {kMorph, 50}, {kCut, 3000},
                     {kEmph, 66}, {kDamp, 0}, {kDrift, 24}, {kWidth, 88}, {kAtk, 500}, {kSus, 100},
                     {kRel, 2800}, {kLsync, "On"}, {kLdiv, "2/1"}, {kLshape, "Saw"}, {kLCut, 100},
                     {kVel, 20}});
    program("FX Collapse", {{kOut, 3}, {kSpA, "Random"}, {kSeed, 32}, {kSpB, "Sub"}, {kMorph, 55},
                     {kStretch, -84}, {kCut, 7000}, {kEmph, 38}, {kDrift, 74}, {kShimmer, 52},
                     {kBloom, -48}, {kDamp, 10}, {kDetune, 64}, {kWidth, 100}, {kAtk, 100}, {kDec, 9000},
                     {kSus, 55}, {kRel, 5000}});
}

#endif // AURA_PROGRAMS_H
