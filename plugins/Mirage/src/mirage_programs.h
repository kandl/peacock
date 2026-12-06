// mirage_programs.h - Mirage's factory bank: Init and 127 programs in eleven categories.
//
// SPDX-License-Identifier: MIT
//
// Included once, at the end of Mirage.cpp. Every program is the Init patch (the parameter
// defaults) with the parameters it lists changed, and its matrix slots from Mod 1 on, so a row
// names only what makes the sound and cannot be the wrong length. A program stops at Ens Mix:
// Steal, Dice and Dice Mode belong to the player and keep their values across a program change.
// Choices are given by their labels. Output levels the bank: every program's loudest 100 ms of
// a held four-note chord at velocity 100 sits within a few dB of the others (tests/check.py).
//
// Matrix scales, for reading the rows: Pitch and Pitch 2 24 semitones at 100 % (1 % = 24 ct),
// PW 0.5, Cutoff 5 octaves, Amp and Pan their whole range, LFO rates x8.

void Mirage::addPrograms()
{
    program("Init", {});

    // ---------------------------------------------------------------- PAD: slow, wide, alive

    program("PAD Dusk Choir", {{kOut, -2}, {kLvl2, 80}, {kFine2, 7}, {kUnison, 2}, {kDetune, 22}, {kSpread, 80},
             {kCut, 1500}, {kRes, 18}, {kFenv, 22}, {kFAtk, 1800}, {kFDec, 4000}, {kFSus, 40}, {kFRel, 3000},
             {kAtk, 900}, {kDec, 3000}, {kSus, 85}, {kRel, 2800}, {kDrift, 25}, {kVintage, 35},
             {kL2Rate, 0.07}, {kL2Shape, "Sine"}, {kEns, "I+II"}, {kEnsMix, 60}},
            {M{"LFO 2", "Cutoff", 10}});

    program("PAD Warm Haze", {{kOut, -4}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 32}, {kLvl2, 45}, {kSaw2, 100}, {kOct2, -1}, {kFine2, -5},
             {kCut, 1100}, {kRes, 10}, {kKtrack, 30}, {kAtk, 700}, {kRel, 2200}, {kDrift, 20}, {kVintage, 25},
             {kWobble, 10}, {kWobRate, 0.35}, {kL1Rate, 0.4}, {kL1Shape, "Triangle"}, {kEns, "I"}, {kEnsMix, 80}},
            {M{"LFO 1", "PW 1", 30}});

    program("PAD Glass Horizon", {{kOut, 0}, {kLvl2, 60}, {kSemi2, 12}, {kSaw2, 0}, {kPul2, 100}, {kPw2, 22}, {kFine2, 4},
             {kFtype, "SVF"}, {kMorph, 62}, {kCut, 2400}, {kRes, 35}, {kHpf, 180}, {kAtk, 1200}, {kRel, 3500},
             {kDrift, 18}, {kVintage, 20}, {kL2Rate, 0.05}, {kEns, "II"}, {kEnsMix, 70}},
            {M{"LFO 2", "Morph", 18}, M{"LFO 2", "PW 2", 25}});

    program("PAD Slow Bloom", {{kOut, -1}, {kLvl2, 70}, {kFine2, -9}, {kCut, 380}, {kRes, 28}, {kFenv, 55}, {kFAtk, 4500},
             {kFDec, 6000}, {kFSus, 60}, {kFRel, 4000}, {kAtk, 2600}, {kSus, 100}, {kRel, 4000}, {kKtrack, 40},
             {kDrift, 22}, {kVintage, 30}, {kEns, "I+II"}, {kEnsMix, 55}});

    program("PAD Oceanic", {{kOut, -1.5}, {kLvl2, 60}, {kSemi2, 7}, {kNoise, 18}, {kCut, 900}, {kRes, 22}, {kAtk, 1600}, {kRel, 4500},
             {kDrift, 30}, {kVintage, 25}, {kWobble, 8}, {kL2Rate, 0.09}, {kL2Shape, "Drift"}, {kEns, "Drift"},
             {kEnsMix, 65}},
            {M{"LFO 2", "Cutoff", 22}, M{"LFO 2", "Noise", 12}, M{"LFO 2", "Pan", 30}});

    program("PAD Old Film", {{kOut, 3}, {kSaw1, 70}, {kPul1, 50}, {kPw1, 40}, {kLvl2, 55}, {kFine2, 8}, {kFtype, "LP 12"},
             {kCut, 2300}, {kHpf, 220}, {kAtk, 500}, {kRel, 2400}, {kDrift, 35}, {kVintage, 55}, {kWobble, 24},
             {kWobRate, 0.45}, {kFlutter, 18}, {kEns, "I"}, {kEnsMix, 50}});

    program("PAD Velvet Fifths", {{kOut, -2.5}, {kLvl2, 75}, {kSemi2, 7}, {kFine2, 3}, {kUnison, 2}, {kDetune, 14}, {kCut, 1300},
             {kRes, 12}, {kFenv, 15}, {kFAtk, 1200}, {kFDec, 3000}, {kFSus, 50}, {kAtk, 800}, {kRel, 3000},
             {kDrift, 20}, {kVintage, 25}, {kEns, "II"}, {kEnsMix, 75}});

    program("PAD Breathing", {{kOut, 5.5}, {kPul1, 60}, {kPw1, 38}, {kLvl2, 50}, {kOct2, 1}, {kFine2, -6}, {kCut, 1600}, {kRes, 20},
             {kAtk, 1500}, {kRel, 3000}, {kDrift, 25}, {kVintage, 20}, {kL2Rate, 0.12}, {kL2Shape, "Sine"},
             {kEns, "I+II"}, {kEnsMix, 55}},
            {M{"LFO 2", "Amp", -35}, M{"LFO 2", "Cutoff", 16}});

    program("PAD Polar Light", {{kOut, -4}, {kLvl2, 70}, {kSemi2, 12}, {kFine2, 6}, {kUnison, 2}, {kDetune, 18}, {kSpread, 90},
             {kFtype, "SVF"}, {kMorph, 30}, {kCut, 1900}, {kRes, 42}, {kAtk, 1400}, {kRel, 4000}, {kDrift, 20},
             {kL2Rate, 0.06}, {kL2Shape, "Triangle"}, {kEns, "I"}, {kEnsMix, 45}},
            {M{"LFO 2", "Morph", 30}, M{"Wander", "Cutoff", 8}});

    program("PAD Cathedral", {{kOut, -1.5}, {kLvl2, 45}, {kOct2, 1}, {kSaw2, 0}, {kPul2, 100}, {kPw2, 25}, {kSub, 35},
             {kSubWave, "Sine"}, {kCut, 2100}, {kRes, 8}, {kKtrack, 25}, {kAtk, 1100}, {kDec, 4000}, {kSus, 90},
             {kRel, 6000}, {kDrift, 15}, {kVintage, 20}, {kEns, "I+II"}, {kEnsMix, 65}});

    program("PAD Soft Static", {{kOut, 1.5}, {kLvl2, 50}, {kFine2, 12}, {kNoise, 34}, {kHpf, 300}, {kCut, 2600}, {kFtype, "LP 12"},
             {kRes, 15}, {kAtk, 1300}, {kRel, 3000}, {kDrift, 30}, {kVintage, 30}, {kFlutter, 10}, {kEns, "Drift"},
             {kEnsMix, 60}},
            {M{"Jitter", "Pitch", 0.3}});

    program("PAD Distant Shore", {{kOut, 0.5}, {kLvl2, 65}, {kSemi2, -12}, {kFine2, 5}, {kCut, 750}, {kRes, 25}, {kFenv, 20},
             {kFAtk, 3000}, {kFDec, 5000}, {kFSus, 30}, {kAtk, 2200}, {kRel, 5000}, {kDrift, 28}, {kVintage, 35},
             {kWobble, 6}, {kL2Rate, 0.04}, {kL2Shape, "Drift"}, {kEns, "I+II"}, {kEnsMix, 70}},
            {M{"LFO 2", "Cutoff", 25}, M{"LFO 2", "Pitch 2", 0.4}});

    program("PAD Night Bloom", {{kOut, 3.5}, {kSaw1, 60}, {kPul1, 60}, {kPw1, 25}, {kLvl2, 60}, {kSemi2, 5}, {kCut, 1000},
             {kRes, 30}, {kFenv, 30}, {kFAtk, 2500}, {kFDec, 4000}, {kFSus, 20}, {kAtk, 1800}, {kRel, 3800},
             {kDrift, 22}, {kVintage, 40}, {kL1Rate, 0.25}, {kEns, "II"}, {kEnsMix, 65}},
            {M{"LFO 1", "PW 1", 35}});

    program("PAD Hollow Wind", {{kOut, -3.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 12}, {kNoise, 26}, {kFtype, "SVF"}, {kMorph, 50},
             {kCut, 1400}, {kRes, 58}, {kAtk, 1600}, {kRel, 3500}, {kDrift, 20}, {kL2Rate, 0.08}, {kL2Shape, "Drift"},
             {kEns, "I"}, {kEnsMix, 60}},
            {M{"LFO 2", "Cutoff", 30}, M{"LFO 2", "Morph", 20}});

    program("PAD Amber Room", {{kOut, -3.5}, {kLvl2, 55}, {kSemi2, 4}, {kFine2, -4}, {kSub, 25}, {kCut, 1250}, {kRes, 15},
             {kDrive, 30}, {kAtk, 650}, {kRel, 2600}, {kDrift, 18}, {kVintage, 45}, {kWobble, 7}, {kEns, "I+II"},
             {kEnsMix, 50}});

    program("PAD Silver Veil", {{kOut, -0.5}, {kSaw1, 40}, {kPul1, 80}, {kPw1, 18}, {kLvl2, 70}, {kOct2, 1}, {kSaw2, 40},
             {kPul2, 60}, {kPw2, 70}, {kFine2, 8}, {kHpf, 400}, {kCut, 5000}, {kFtype, "LP 12"}, {kAtk, 1000},
             {kRel, 4000}, {kDrift, 20}, {kVintage, 20}, {kL1Rate, 0.3}, {kL2Rate, 0.21}, {kEns, "I+II"},
             {kEnsMix, 80}},
            {M{"LFO 1", "PW 1", 25}, M{"LFO 2", "PW 2", -25}});

    // ---------------------------------------------------------------- DRIFT: instability first

    program("DRIFT Seasick", {{kOut, 2}, {kSaw1, 80}, {kPul1, 40}, {kLvl2, 60}, {kFine2, 10}, {kCut, 1700}, {kRes, 15},
             {kAtk, 300}, {kRel, 1800}, {kDrift, 65}, {kVintage, 60}, {kWobble, 45}, {kWobRate, 0.3}, {kEns, "I"},
             {kEnsMix, 50}});

    program("DRIFT Unstable Fifth", {{kOut, -0.5}, {kLvl2, 70}, {kSemi2, 7}, {kCut, 1500}, {kRes, 20}, {kAtk, 200}, {kRel, 1500},
             {kDrift, 80}, {kVintage, 50}, {kEns, "II"}, {kEnsMix, 55}},
            {M{"Wander", "Pitch 2", 1.2}});

    program("DRIFT Melting Clock", {{kOut, -1}, {kPul1, 70}, {kPw1, 30}, {kLvl2, 50}, {kOct2, 1}, {kCut, 2200}, {kFtype, "LP 12"},
             {kAtk, 150}, {kRel, 1600}, {kDrift, 40}, {kVintage, 40}, {kWobble, 38}, {kWobSync, "On"},
             {kWobDiv, "1/2"}, {kFlutter, 25}, {kEns, "I"}, {kEnsMix, 55}});

    program("DRIFT Out Of Tune", {{kOut, -0.5}, {kUnison, 3}, {kDetune, 38}, {kSpread, 85}, {kCut, 2600}, {kRes, 10}, {kAtk, 80},
             {kRel, 1200}, {kDrift, 50}, {kVintage, 100}, {kEns, "Drift"}, {kEnsMix, 45}});

    program("DRIFT Broken Radio", {{kOut, 1.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 20}, {kNoise, 22}, {kHpf, 500}, {kFtype, "LP 12"},
             {kCut, 2800}, {kRes, 35}, {kAtk, 40}, {kRel, 900}, {kDrift, 60}, {kVintage, 70}, {kFlutter, 45},
             {kL2Rate, 4.0}, {kL2Shape, "S&H"}},
            {M{"Jitter", "Pitch", 1.0}, M{"LFO 2", "Cutoff", 18}});

    program("DRIFT Detuned Dream", {{kOut, -3.5}, {kLvl2, 80}, {kFine2, -14}, {kUnison, 2}, {kDetune, 26}, {kCut, 1400},
             {kRes, 18}, {kFenv, 18}, {kFAtk, 600}, {kFDec, 2500}, {kFSus, 40}, {kAtk, 450}, {kRel, 2500},
             {kDrift, 55}, {kVintage, 55}, {kWobble, 14}, {kEns, "I+II"}, {kEnsMix, 60}});

    program("DRIFT Heat Haze", {{kOut, -2.5}, {kPul1, 50}, {kPw1, 42}, {kLvl2, 55}, {kSemi2, 12}, {kSaw2, 0}, {kPul2, 100},
             {kPw2, 30}, {kFtype, "SVF"}, {kMorph, 20}, {kCut, 2000}, {kRes, 30}, {kAtk, 900}, {kRel, 2500},
             {kDrift, 70}, {kVintage, 45}, {kFlutter, 12}, {kL1Rate, 7.0}, {kEns, "Drift"}, {kEnsMix, 70}},
            {M{"LFO 1", "Pitch 2", 0.3}, M{"Wander", "Morph", 20}});

    program("DRIFT Lost Signal", {{kOut, -0.5}, {kLvl2, 60}, {kSemi2, -5}, {kSync, "On"}, {kOct2, 1}, {kCut, 2400}, {kRes, 25},
             {kAtk, 120}, {kRel, 1400}, {kDrift, 75}, {kVintage, 60}, {kWobble, 20}, {kFlutter, 20}},
            {M{"Wander", "Pitch 2", 6}, M{"Jitter", "Cutoff", 6}});

    program("DRIFT Bent Choir", {{kOut, -4.5}, {kLvl2, 70}, {kSemi2, 3}, {kUnison, 2}, {kDetune, 30}, {kFtype, "SVF"}, {kMorph, 45},
             {kCut, 1100}, {kRes, 50}, {kAtk, 1000}, {kRel, 3000}, {kDrift, 60}, {kVintage, 50}, {kWobble, 18},
             {kL2Rate, 0.1}, {kL2Shape, "Drift"}, {kEns, "I+II"}, {kEnsMix, 55}},
            {M{"LFO 2", "Morph", 25}});

    program("DRIFT Wow And Flutter", {{kOut, 3.5}, {kPul1, 40}, {kPw1, 35}, {kCut, 3000}, {kFtype, "LP 12"}, {kHpf, 120},
             {kAtk, 30}, {kDec, 2500}, {kSus, 60}, {kRel, 1200}, {kDrift, 30}, {kVintage, 40}, {kWobble, 55},
             {kWobRate, 0.55}, {kFlutter, 50}});

    program("DRIFT Slow Slide", {{kOut, 0}, {kVmode, "Poly 2"}, {kGlide, 450}, {kLvl2, 60}, {kFine2, 9}, {kCut, 1600}, {kRes, 20},
             {kAtk, 250}, {kRel, 1800}, {kDrift, 55}, {kVintage, 45}, {kWobble, 12}, {kEns, "I"}, {kEnsMix, 60}});

    program("DRIFT Mirage", {{kOut, 2.5}, {kPul1, 45}, {kPw1, 30}, {kUnison, 4}, {kDetune, 24}, {kSpread, 100}, {kCut, 1800},
             {kRes, 22}, {kAtk, 1200}, {kRel, 3500}, {kDrift, 70}, {kVintage, 70}, {kWobble, 16}, {kFlutter, 8},
             {kEns, "Drift"}, {kEnsMix, 65}});

    // ---------------------------------------------------------------- KEYS: wobbly keyboards

    program("KEYS Worn Piano", {{kOut, 1.5}, {kSaw1, 40}, {kPul1, 80}, {kPw1, 22}, {kLvl2, 35}, {kOct2, 1}, {kCut, 900}, {kRes, 8},
             {kFenv, 38}, {kFDec, 700}, {kFSus, 10}, {kKtrack, 60}, {kVelFilt, 50}, {kAtk, 1}, {kDec, 2600},
             {kSus, 15}, {kRel, 500}, {kVelSens, 60}, {kDrift, 20}, {kVintage, 45}, {kWobble, 10}});

    program("KEYS Dream Tines", {{kOut, 1}, {kSaw1, 30}, {kPul1, 60}, {kPw1, 45}, {kLvl2, 30}, {kSemi2, 19}, {kSaw2, 0},
             {kPul2, 100}, {kCut, 700}, {kFtype, "LP 12"}, {kFenv, 45}, {kFDec, 400}, {kFSus, 0}, {kKtrack, 80},
             {kVelFilt, 60}, {kAtk, 1}, {kDec, 3200}, {kSus, 20}, {kRel, 700}, {kVelSens, 55}, {kDrift, 15},
             {kVintage, 25}, {kL2Rate, 4.5}, {kEns, "I"}, {kEnsMix, 60}},
            {M{"LFO 2", "Pan", 40}});

    program("KEYS Soft Snap", {{kOut, 1.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 14}, {kFtype, "LP 12"}, {kCut, 1100}, {kRes, 32},
             {kFenv, 50}, {kFDec, 180}, {kFSus, 0}, {kKtrack, 70}, {kVelFilt, 60}, {kHpf, 160}, {kAtk, 1},
             {kDec, 900}, {kSus, 0}, {kRel, 120}, {kVelSens, 55}, {kDrift, 15}, {kVintage, 30}});

    program("KEYS Toy Bell", {{kOut, -3.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 50}, {kSemi2, 19}, {kPmOsc, 42}, {kCut, 4200}, {kFtype, "LP 12"}, {kAtk, 1}, {kDec, 1800},
             {kSus, 0}, {kRel, 900}, {kVelSens, 50}, {kDrift, 12}, {kVintage, 25}, {kEns, "II"}, {kEnsMix, 50}},
            {M{"Amp Env", "PolyMod", -40}});

    program("KEYS Organ Drift", {{kOut, -8}, {kSaw1, 0}, {kPul1, 100}, {kLvl2, 55}, {kOct2, 1}, {kSaw2, 0}, {kPul2, 100},
             {kSub, 40}, {kSubWave, "Sine"}, {kCut, 3400}, {kFtype, "LP 12"}, {kAtk, 4}, {kSus, 100}, {kRel, 90},
             {kVelSens, 0}, {kDrift, 25}, {kVintage, 30}, {kL2Rate, 6.2}, {kEns, "II"}, {kEnsMix, 70}},
            {M{"LFO 2", "Pitch", 0.25}});

    program("KEYS Cassette Keys", {{kOut, 9.5}, {kSaw1, 60}, {kPul1, 50}, {kPw1, 30}, {kCut, 1000}, {kRes, 12}, {kFenv, 35},
             {kFDec, 900}, {kFSus, 15}, {kKtrack, 50}, {kHpf, 180}, {kAtk, 2}, {kDec, 2200}, {kSus, 35}, {kRel, 600},
             {kVelSens, 50}, {kDrift, 30}, {kVintage, 50}, {kWobble, 30}, {kWobRate, 0.4}, {kFlutter, 30},
             {kEns, "I"}, {kEnsMix, 40}});

    program("KEYS Glass Keys", {{kOut, 1}, {kSaw1, 0}, {kPul1, 70}, {kPw1, 30}, {kLvl2, 45}, {kSemi2, 24}, {kSaw2, 0},
             {kPul2, 100}, {kPw2, 40}, {kFtype, "SVF"}, {kMorph, 70}, {kCut, 1800}, {kRes, 25}, {kAtk, 1},
             {kDec, 1600}, {kSus, 10}, {kRel, 800}, {kVelSens, 50}, {kDrift, 12}, {kEns, "I+II"}, {kEnsMix, 55}});

    program("KEYS Felt Keys", {{kOut, 12}, {kSaw1, 70}, {kPul1, 30}, {kCut, 480}, {kRes, 5}, {kFenv, 28}, {kFAtk, 5}, {kFDec, 500},
             {kKtrack, 75}, {kVelFilt, 70}, {kAtk, 6}, {kDec, 1800}, {kSus, 10}, {kRel, 400}, {kVelSens, 65},
             {kDrift, 15}, {kVintage, 35}, {kEns, "I"}, {kEnsMix, 35}});

    program("KEYS Warm Reed", {{kOut, -5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 38}, {kLvl2, 25}, {kFine2, 6}, {kDrive, 35},
             {kCut, 1500}, {kFtype, "LP 12"}, {kRes, 15}, {kFenv, 30}, {kFDec, 500}, {kFSus, 20}, {kKtrack, 50},
             {kVelFilt, 60}, {kAtk, 2}, {kDec, 2000}, {kSus, 40}, {kRel, 300}, {kVelSens, 55}, {kDrift, 18},
             {kVintage, 35}, {kL2Rate, 5.0}},
            {M{"LFO 2", "Amp", -18}});

    program("KEYS Music Box", {{kOut, -3}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 50}, {kOct1, 1}, {kLvl2, 30}, {kOct2, 2}, {kSaw2, 0},
             {kPul2, 100}, {kFtype, "LP 12"}, {kCut, 3500}, {kHpf, 300}, {kAtk, 1}, {kDec, 1200}, {kSus, 0},
             {kRel, 1200}, {kVelSens, 45}, {kDrift, 20}, {kVintage, 30}, {kWobble, 15}, {kFlutter, 10},
             {kEns, "I"}, {kEnsMix, 40}});

    program("KEYS Lofi Harpsi", {{kOut, 2.5}, {kSaw1, 40}, {kPul1, 80}, {kPw1, 18}, {kLvl2, 50}, {kOct2, 1}, {kSync, "On"},
             {kSemi2, 7}, {kHpf, 250}, {kCut, 3200}, {kFtype, "LP 12"}, {kFenv, 25}, {kFDec, 300}, {kAtk, 1},
             {kDec, 1100}, {kSus, 0}, {kRel, 350}, {kVelSens, 40}, {kDrift, 20}, {kVintage, 45}, {kFlutter, 18}});

    program("KEYS Sunday Organ", {{kOut, -7.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 50}, {kLvl2, 70}, {kOct2, 1}, {kSaw2, 0}, {kPul2, 80},
             {kPw2, 30}, {kSub, 50}, {kCut, 2600}, {kFtype, "LP 12"}, {kAtk, 8}, {kSus, 100}, {kRel, 150},
             {kVelSens, 0}, {kDrift, 15}, {kVintage, 25}, {kWobble, 8}, {kL1Rate, 5.8}, {kL1Delay, 600},
             {kEns, "I+II"}, {kEnsMix, 60}},
            {M{"LFO 1", "Pitch", 0.35}});

    // ---------------------------------------------------------------- POLY: chords and stabs

    program("POLY Chord Stab", {{kOut, 3.5}, {kLvl2, 70}, {kFine2, 8}, {kCut, 650}, {kRes, 30}, {kFenv, 55}, {kFDec, 320},
             {kFSus, 0}, {kKtrack, 40}, {kVelFilt, 40}, {kAtk, 1}, {kDec, 650}, {kSus, 0}, {kRel, 300},
             {kDrift, 15}, {kVintage, 30}, {kEns, "I"}, {kEnsMix, 55}});

    program("POLY Sync Sweep", {{kOut, -0.5}, {kLvl2, 90}, {kLvl1, 30}, {kSync, "On"}, {kOct2, 1}, {kPmEnv, 30}, {kCut, 3500},
             {kRes, 15}, {kFenv, 20}, {kFDec, 1200}, {kFSus, 30}, {kAtk, 2}, {kDec, 1500}, {kSus, 60}, {kRel, 500},
             {kDrift, 15}, {kVintage, 25}});

    program("POLY Sunset Chords", {{kOut, -1.5}, {kLvl2, 80}, {kFine2, -7}, {kUnison, 2}, {kDetune, 16}, {kCut, 1300}, {kRes, 20},
             {kFenv, 30}, {kFAtk, 40}, {kFDec, 1600}, {kFSus, 35}, {kAtk, 30}, {kDec, 2500}, {kSus, 70}, {kRel, 1500},
             {kDrift, 25}, {kVintage, 40}, {kEns, "I+II"}, {kEnsMix, 55}});

    program("POLY Night Drive", {{kOut, 3}, {kSaw1, 60}, {kPul1, 70}, {kPw1, 28}, {kLvl2, 60}, {kSemi2, 12}, {kFine2, 5},
             {kCut, 800}, {kRes, 38}, {kFenv, 45}, {kFDec, 500}, {kFSus, 15}, {kAtk, 3}, {kDec, 900}, {kSus, 40},
             {kRel, 400}, {kDrift, 18}, {kVintage, 30}, {kEns, "II"}, {kEnsMix, 50}});

    program("POLY PWM Chords", {{kOut, -4}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 35}, {kLvl2, 70}, {kSaw2, 0}, {kPul2, 100},
             {kPw2, 60}, {kFine2, 4}, {kCut, 1900}, {kFtype, "LP 12"}, {kRes, 10}, {kAtk, 15}, {kDec, 1800},
             {kSus, 75}, {kRel, 900}, {kDrift, 15}, {kVintage, 25}, {kL1Rate, 0.7}, {kL2Rate, 0.43}, {kEns, "I"},
             {kEnsMix, 65}},
            {M{"LFO 1", "PW 1", 40}, M{"LFO 2", "PW 2", 35}});

    program("POLY Rave Stab", {{kOut, 0}, {kLvl2, 80}, {kSemi2, 7}, {kCut, 520}, {kRes, 55}, {kFenv, 62}, {kFDec, 260},
             {kFSus, 0}, {kDrive, 35}, {kAtk, 1}, {kDec, 420}, {kSus, 0}, {kRel, 200}, {kDrift, 10}, {kVintage, 20}});

    program("POLY Soft Saws", {{kOut, -3.5}, {kLvl2, 60}, {kFine2, 10}, {kCut, 2200}, {kRes, 6}, {kFtype, "LP 12"}, {kAtk, 40},
             {kRel, 1100}, {kDrift, 20}, {kVintage, 30}, {kEns, "I"}, {kEnsMix, 70}});

    program("POLY Dub Chord", {{kOut, 10}, {kSaw1, 70}, {kPul1, 40}, {kPw1, 40}, {kLvl2, 50}, {kSemi2, 12}, {kHpf, 260},
             {kCut, 900}, {kRes, 45}, {kFenv, 40}, {kFDec, 220}, {kFSus, 5}, {kAtk, 1}, {kDec, 380}, {kSus, 0},
             {kRel, 260}, {kDrift, 20}, {kVintage, 35}, {kEns, "II"}, {kEnsMix, 45}});

    program("POLY Fifth Stack", {{kOut, -1}, {kLvl2, 85}, {kSemi2, 7}, {kSub, 30}, {kUnison, 2}, {kDetune, 12}, {kCut, 1500},
             {kRes, 22}, {kFenv, 25}, {kFDec, 900}, {kFSus, 40}, {kAtk, 5}, {kDec, 1200}, {kSus, 70}, {kRel, 700},
             {kDrift, 20}, {kVintage, 25}, {kEns, "I"}, {kEnsMix, 45}});

    program("POLY Velvet Stab", {{kOut, 4}, {kPul1, 50}, {kPw1, 30}, {kLvl2, 55}, {kFine2, -6}, {kFtype, "SVF"}, {kCut, 900},
             {kRes, 35}, {kFenv, 50}, {kFDec, 450}, {kFSus, 10}, {kVelFilt, 50}, {kAtk, 2}, {kDec, 700}, {kSus, 20},
             {kRel, 450}, {kDrift, 18}, {kVintage, 35}, {kEns, "I+II"}, {kEnsMix, 50}});

    program("POLY Detroit Keys", {{kOut, -1.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 45}, {kLvl2, 60}, {kSaw2, 0}, {kPul2, 100},
             {kPw2, 25}, {kSemi2, 12}, {kCut, 1200}, {kRes, 25}, {kFenv, 35}, {kFDec, 350}, {kFSus, 10}, {kAtk, 1},
             {kDec, 800}, {kSus, 25}, {kRel, 350}, {kDrift, 15}, {kVintage, 25}, {kEns, "I"}, {kEnsMix, 60}});

    program("POLY Wide Unison", {{kOut, -1.5}, {kLvl2, 70}, {kFine2, 5}, {kUnison, 4}, {kDetune, 30}, {kSpread, 100}, {kCut, 2000},
             {kRes, 12}, {kFenv, 20}, {kFDec, 700}, {kFSus, 50}, {kAtk, 10}, {kDec, 1200}, {kSus, 80}, {kRel, 800},
             {kDrift, 15}, {kVintage, 20}});

    // ---------------------------------------------------------------- BRASS

    program("BRASS Analog Horns", {{kOut, -1}, {kLvl2, 80}, {kFine2, 7}, {kCut, 700}, {kRes, 12}, {kFenv, 42}, {kFAtk, 70},
             {kFDec, 700}, {kFSus, 45}, {kKtrack, 40}, {kVelFilt, 45}, {kAtk, 35}, {kDec, 1200}, {kSus, 85},
             {kRel, 400}, {kDrift, 18}, {kVintage, 35}, {kEns, "I"}, {kEnsMix, 40}});

    program("BRASS Soft Section", {{kOut, -2}, {kLvl2, 70}, {kFine2, -8}, {kUnison, 2}, {kDetune, 14}, {kFtype, "LP 12"},
             {kCut, 600}, {kRes, 8}, {kFenv, 35}, {kFAtk, 160}, {kFDec, 1200}, {kFSus, 50}, {kKtrack, 40},
             {kAtk, 90}, {kSus, 90}, {kRel, 600}, {kDrift, 20}, {kVintage, 35}, {kEns, "I+II"}, {kEnsMix, 50}});

    program("BRASS Sync Brass", {{kOut, -2}, {kLvl2, 85}, {kLvl1, 50}, {kSync, "On"}, {kSemi2, 5}, {kPmEnv, 12}, {kCut, 1100},
             {kRes, 15}, {kFenv, 35}, {kFAtk, 40}, {kFDec, 600}, {kFSus, 40}, {kAtk, 20}, {kSus, 85}, {kRel, 350},
             {kDrift, 15}, {kVintage, 25}});

    program("BRASS Fanfare Five", {{kOut, -1}, {kLvl2, 80}, {kSemi2, 7}, {kFine2, 4}, {kCut, 900}, {kRes, 10}, {kFenv, 40},
             {kFAtk, 50}, {kFDec, 500}, {kFSus, 55}, {kAtk, 25}, {kSus, 90}, {kRel, 450}, {kDrift, 12},
             {kVintage, 25}, {kEns, "II"}, {kEnsMix, 40}});

    program("BRASS Tape Brass", {{kOut, 1}, {kLvl2, 75}, {kFine2, 9}, {kCut, 800}, {kRes, 14}, {kFenv, 38}, {kFAtk, 90},
             {kFDec, 900}, {kFSus, 40}, {kAtk, 50}, {kSus, 85}, {kRel, 500}, {kHpf, 140}, {kDrift, 30}, {kVintage, 50},
             {kWobble, 26}, {kWobRate, 0.5}, {kFlutter, 20}});

    program("BRASS Velvet Horns", {{kOut, -1}, {kPul1, 50}, {kPw1, 40}, {kLvl2, 70}, {kFine2, 6}, {kFtype, "SVF"}, {kCut, 750},
             {kRes, 18}, {kFenv, 40}, {kFAtk, 120}, {kFDec, 1000}, {kFSus, 45}, {kAtk, 70}, {kSus, 90}, {kRel, 600},
             {kDrift, 18}, {kVintage, 30}, {kEns, "I"}, {kEnsMix, 55}});

    program("BRASS Bright Stab", {{kOut, -2}, {kLvl2, 85}, {kFine2, 10}, {kCut, 1200}, {kRes, 20}, {kFenv, 48}, {kFAtk, 10},
             {kFDec, 300}, {kFSus, 20}, {kDrive, 30}, {kAtk, 5}, {kDec, 500}, {kSus, 40}, {kRel, 250}, {kDrift, 10},
             {kVintage, 20}});

    program("BRASS Low Brass", {{kOut, -0.5}, {kLvl2, 70}, {kOct2, -1}, {kFine2, 5}, {kSub, 30}, {kCut, 450}, {kRes, 15},
             {kFenv, 40}, {kFAtk, 80}, {kFDec, 800}, {kFSus, 35}, {kKtrack, 50}, {kAtk, 40}, {kSus, 90}, {kRel, 400},
             {kDrift, 15}, {kVintage, 30}});

    program("BRASS Swell Brass", {{kOut, -2.5}, {kLvl2, 80}, {kFine2, -6}, {kUnison, 2}, {kDetune, 18}, {kCut, 500}, {kRes, 12},
             {kFenv, 45}, {kFAtk, 1400}, {kFDec, 2000}, {kFSus, 60}, {kAtk, 900}, {kSus, 100}, {kRel, 1200},
             {kDrift, 22}, {kVintage, 35}, {kEns, "I+II"}, {kEnsMix, 45}});

    program("BRASS Drifting Horns", {{kOut, -1}, {kLvl2, 75}, {kSemi2, 12}, {kFine2, 8}, {kCut, 850}, {kRes, 15}, {kFenv, 38},
             {kFAtk, 100}, {kFDec, 1000}, {kFSus, 45}, {kAtk, 60}, {kSus, 85}, {kRel, 700}, {kDrift, 55},
             {kVintage, 55}, {kWobble, 10}, {kL1Rate, 5.5}, {kL1Delay, 700}, {kEns, "I"}, {kEnsMix, 45}},
            {M{"LFO 1", "Pitch", 0.4}});

    // ---------------------------------------------------------------- STR: strings

    program("STRING Ensemble", {{kOut, -2.5}, {kLvl2, 80}, {kFine2, 9}, {kFtype, "LP 12"}, {kCut, 3800}, {kRes, 5}, {kHpf, 160},
             {kAtk, 350}, {kDec, 2000}, {kSus, 90}, {kRel, 1500}, {kDrift, 20}, {kVintage, 25}, {kEns, "I+II"},
             {kEnsMix, 75}});

    program("STRING Slow Strings", {{kOut, -4.5}, {kLvl2, 75}, {kFine2, -8}, {kUnison, 2}, {kDetune, 18}, {kFtype, "LP 12"},
             {kCut, 2600}, {kHpf, 120}, {kAtk, 1400}, {kSus, 100}, {kRel, 3000}, {kDrift, 22}, {kVintage, 30},
             {kEns, "I+II"}, {kEnsMix, 70}});

    program("STRING Cello Haze", {{kOut, 1}, {kLvl2, 70}, {kOct2, -1}, {kFine2, 6}, {kCut, 900}, {kRes, 12}, {kKtrack, 50},
             {kAtk, 280}, {kSus, 95}, {kRel, 1200}, {kDrift, 25}, {kVintage, 35}, {kL1Rate, 5.2}, {kL1Delay, 800},
             {kEns, "I"}, {kEnsMix, 55}},
            {M{"LFO 1", "Pitch", 0.35}});

    program("STRING Pizzicato", {{kOut, 4.5}, {kLvl2, 70}, {kFine2, 7}, {kFtype, "LP 12"}, {kCut, 800}, {kFenv, 45}, {kFDec, 150},
             {kKtrack, 60}, {kAtk, 1}, {kDec, 300}, {kSus, 0}, {kRel, 250}, {kVelSens, 60}, {kDrift, 15},
             {kVintage, 30}, {kEns, "I+II"}, {kEnsMix, 60}});

    program("STRING Worn Strings", {{kOut, -3.5}, {kLvl2, 75}, {kFine2, 11}, {kFtype, "LP 12"}, {kCut, 2800}, {kHpf, 200}, {kAtk, 500},
             {kSus, 90}, {kRel, 2000}, {kDrift, 35}, {kVintage, 55}, {kWobble, 28}, {kWobRate, 0.42},
             {kFlutter, 20}, {kEns, "I+II"}, {kEnsMix, 60}});

    program("STRING Bright Strings", {{kOut, -3}, {kLvl2, 85}, {kFine2, 6}, {kUnison, 2}, {kDetune, 12}, {kCut, 6000}, {kHpf, 260},
             {kFtype, "LP 12"}, {kAtk, 220}, {kSus, 90}, {kRel, 1300}, {kDrift, 15}, {kVintage, 20}, {kEns, "I+II"},
             {kEnsMix, 70}});

    program("STRING Viola Fifths", {{kOut, -1.5}, {kLvl2, 70}, {kSemi2, 7}, {kFine2, 3}, {kFtype, "LP 12"}, {kCut, 2000}, {kHpf, 140},
             {kAtk, 400}, {kSus, 90}, {kRel, 1800}, {kDrift, 20}, {kVintage, 30}, {kEns, "II"}, {kEnsMix, 70}});

    program("STRING Choir Strings", {{kOut, -5.5}, {kLvl2, 70}, {kFine2, 8}, {kFtype, "SVF"}, {kMorph, 35}, {kCut, 1300}, {kRes, 40},
             {kAtk, 700}, {kSus, 95}, {kRel, 2500}, {kDrift, 25}, {kVintage, 30}, {kL2Rate, 0.11}, {kEns, "I+II"},
             {kEnsMix, 65}},
            {M{"LFO 2", "Morph", 15}});

    program("STRING Tremolo", {{kOut, -4}, {kLvl2, 80}, {kFine2, 7}, {kFtype, "LP 12"}, {kCut, 3200}, {kHpf, 150}, {kAtk, 200},
             {kSus, 90}, {kRel, 1200}, {kDrift, 18}, {kVintage, 25}, {kL1Sync, "On"}, {kL1Div, "1/16"},
             {kL1Shape, "Triangle"}, {kEns, "I+II"}, {kEnsMix, 60}},
            {M{"LFO 1", "Amp", -55}});

    program("STRING Distant Strings", {{kOut, 0}, {kUnison, 3}, {kDetune, 20}, {kSpread, 95},
             {kFtype, "LP 12"}, {kCut, 1500}, {kHpf, 250}, {kAtk, 1800}, {kSus, 100}, {kRel, 4000}, {kDrift, 30},
             {kVintage, 40}, {kWobble, 8}, {kEns, "I+II"}, {kEnsMix, 75}});

    // ---------------------------------------------------------------- BASS

    program("BASS Round Sub", {{kOut, 6.5}, {kLvl1, 45}, {kSub, 90}, {kSubWave, "Sine"}, {kOct1, -1}, {kCut, 380}, {kRes, 10},
             {kFenv, 20}, {kFDec, 300}, {kAtk, 2}, {kDec, 1500}, {kSus, 80}, {kRel, 200}, {kVmode, "Mono"},
             {kVintage, 15}});

    program("BASS Acid Line", {{kOut, 6.5}, {kSaw1, 100}, {kOct1, -1}, {kCut, 280}, {kRes, 72}, {kFenv, 62}, {kFDec, 220},
             {kFSus, 0}, {kVelFilt, 70}, {kDrive, 40}, {kAtk, 1}, {kDec, 500}, {kSus, 70}, {kRel, 120},
             {kVmode, "Legato"}, {kGlide, 70}, {kDrift, 10}});

    program("BASS Pulse Bass", {{kOut, 3.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 30}, {kOct1, -1}, {kSub, 50}, {kCut, 600}, {kRes, 18},
             {kFenv, 40}, {kFDec, 280}, {kFSus, 20}, {kAtk, 1}, {kDec, 900}, {kSus, 60}, {kRel, 150}, {kVmode, "Mono"},
             {kDrift, 10}, {kVintage, 20}});

    program("BASS Sync Bass", {{kOut, 7}, {kLvl1, 40}, {kLvl2, 90}, {kSync, "On"}, {kOct1, -1}, {kOct2, 0}, {kPmEnv, 22},
             {kCut, 1200}, {kRes, 20}, {kFenv, 30}, {kFDec, 300}, {kFSus, 10}, {kAtk, 1}, {kDec, 600}, {kSus, 50},
             {kRel, 150}, {kVmode, "Mono"}, {kSub, 40}});

    program("BASS Wobble Bass", {{kOut, 3.5}, {kLvl2, 70}, {kOct1, -1}, {kOct2, -1}, {kFine2, 9}, {kSub, 50}, {kCut, 300},
             {kRes, 45}, {kDrive, 45}, {kAtk, 2}, {kSus, 100}, {kRel, 150}, {kVmode, "Legato"}, {kGlide, 40},
             {kL2Sync, "On"}, {kL2Div, "1/8"}, {kL2Shape, "Sine"}},
            {M{"LFO 2", "Cutoff", 45}});

    program("BASS Fat Unison", {{kOut, 2.5}, {kLvl2, 80}, {kOct1, -1}, {kOct2, -1}, {kFine2, -7}, {kUnison, 2}, {kDetune, 20},
             {kSpread, 40}, {kCut, 700}, {kRes, 15}, {kFenv, 35}, {kFDec, 400}, {kFSus, 20}, {kAtk, 1}, {kSus, 80},
             {kRel, 180}, {kVmode, "Mono"}, {kDrift, 12}});

    program("BASS Drift Bass", {{kOut, 9}, {kSaw1, 60}, {kPul1, 50}, {kPw1, 40}, {kOct1, -1}, {kLvl2, 50}, {kOct2, -1}, {kFine2, 12},
             {kCut, 550}, {kRes, 20}, {kFenv, 30}, {kFDec, 500}, {kFSus, 25}, {kAtk, 2}, {kSus, 85}, {kRel, 250},
             {kVmode, "Mono"}, {kDrift, 45}, {kVintage, 50}, {kWobble, 12}});

    program("BASS Rubber Bass", {{kOut, 4.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 45}, {kOct1, -1}, {kSub, 60}, {kSubWave, "Sine"},
             {kPmEnv, -20}, {kFAtk, 1}, {kFDec, 90}, {kFSus, 0}, {kCut, 500}, {kRes, 30}, {kFenv, 40}, {kAtk, 1},
             {kDec, 700}, {kSus, 50}, {kRel, 120}, {kVmode, "Mono"}});

    program("BASS Deep Pluck", {{kOut, 4.5}, {kOct1, -1}, {kSub, 45}, {kCut, 260}, {kRes, 25}, {kFenv, 50}, {kFDec, 180},
             {kFSus, 0}, {kKtrack, 40}, {kAtk, 1}, {kDec, 600}, {kSus, 0}, {kRel, 200}, {kVelSens, 55}, {kVintage, 20}});

    program("BASS FM Growl", {{kOut, 7}, {kSaw1, 70}, {kOct1, -1}, {kLvl2, 0}, {kOct2, -1}, {kSemi2, 7}, {kPmOsc, 35},
             {kPmFilt, "On"}, {kCut, 450}, {kRes, 30}, {kDrive, 50}, {kFenv, 30}, {kFDec, 400}, {kFSus, 20},
             {kAtk, 1}, {kSus, 90}, {kRel, 150}, {kVmode, "Mono"}, {kL2Sync, "On"}, {kL2Div, "1/4"}},
            {M{"LFO 2", "PolyMod", 40}});

    program("BASS Tape Bass", {{kOut, 10}, {kSaw1, 70}, {kPul1, 40}, {kPw1, 35}, {kOct1, -1}, {kSub, 40}, {kCut, 480}, {kRes, 12},
             {kFenv, 25}, {kFDec, 350}, {kAtk, 2}, {kDec, 1200}, {kSus, 60}, {kRel, 220}, {kVmode, "Mono"},
             {kDrift, 25}, {kVintage, 40}, {kWobble, 22}, {kWobRate, 0.5}, {kFlutter, 15}});

    program("BASS Ladder Low", {{kOut, 7}, {kOct1, -1}, {kLvl2, 60}, {kOct2, -1}, {kSaw2, 0}, {kPul2, 100}, {kCut, 350},
             {kRes, 35}, {kDrive, 55}, {kFenv, 38}, {kFDec, 350}, {kFSus, 25}, {kKtrack, 30}, {kAtk, 1}, {kSus, 90},
             {kRel, 160}, {kVmode, "Legato"}, {kGlide, 50}});

    program("BASS Phasing Saws", {{kOut, -1}, {kLvl2, 90}, {kOct1, -1}, {kOct2, -1}, {kFine2, 18}, {kUnison, 2}, {kDetune, 25},
             {kSpread, 30}, {kCut, 900}, {kRes, 10}, {kDrive, 25}, {kAtk, 3}, {kSus, 100}, {kRel, 250},
             {kVmode, "Legato"}, {kGlide, 30}, {kDrift, 20}, {kL2Rate, 0.18}},
            {M{"LFO 2", "Cutoff", 15}});

    program("BASS Soft Pick", {{kOut, 8.5}, {kSaw1, 50}, {kPul1, 70}, {kPw1, 25}, {kOct1, -1}, {kSub, 35}, {kSubWave, "Sine"},
             {kFtype, "LP 12"}, {kCut, 420}, {kFenv, 35}, {kFDec, 160}, {kVelFilt, 60}, {kAtk, 1}, {kDec, 900},
             {kSus, 30}, {kRel, 180}, {kVelSens, 50}, {kVmode, "Mono"}, {kVintage, 25}});

    // ---------------------------------------------------------------- LEAD

    program("LEAD Detuned Lead", {{kOut, 2}, {kLvl2, 80}, {kFine2, 12}, {kUnison, 3}, {kDetune, 22}, {kSpread, 50}, {kCut, 2600},
             {kRes, 15}, {kFenv, 20}, {kFDec, 500}, {kFSus, 50}, {kAtk, 5}, {kSus, 90}, {kRel, 350},
             {kVmode, "Legato"}, {kGlide, 80}, {kDrift, 25}, {kVintage, 30}, {kL1Rate, 5.5}, {kL1Delay, 500}},
            {M{"LFO 1", "Pitch", 0.5}});

    program("LEAD Sync Lead", {{kOut, 6.5}, {kLvl1, 30}, {kLvl2, 90}, {kSync, "On"}, {kOct2, 1}, {kSemi2, 3}, {kCut, 3800},
             {kRes, 12}, {kAtk, 3}, {kSus, 90}, {kRel, 300}, {kVmode, "Legato"}, {kGlide, 60}, {kDrift, 15},
             {kL1Rate, 5.0}, {kL1Delay, 400}},
            {M{"LFO 1", "Pitch", 0.4}, M{"Wheel", "Pitch 2", 30}});

    program("LEAD Square Lead", {{kOut, 1.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 50}, {kLvl2, 50}, {kSaw2, 0}, {kPul2, 100},
             {kPw2, 25}, {kOct2, 1}, {kFtype, "LP 12"}, {kCut, 2400}, {kRes, 20}, {kAtk, 4}, {kSus, 90}, {kRel, 250},
             {kVmode, "Mono"}, {kGlide, 40}, {kDrift, 15}, {kL1Rate, 5.8}, {kL1Delay, 450}},
            {M{"LFO 1", "Pitch", 0.4}});

    program("LEAD Whistle", {{kOut, 3}, {kSaw1, 0}, {kPul1, 0}, {kLvl1, 0}, {kSub, 100}, {kSubWave, "Sine"}, {kOct1, 2},
             {kNoise, 5}, {kCut, 5000}, {kAtk, 30}, {kSus, 90}, {kRel, 300}, {kVmode, "Legato"}, {kGlide, 90},
             {kDrift, 20}, {kVintage, 20}, {kL1Rate, 5.2}, {kL1Delay, 350}},
            {M{"LFO 1", "Pitch", 0.6}});

    program("LEAD Wobbly Lead", {{kOut, 8}, {kSaw1, 70}, {kPul1, 50}, {kPw1, 30}, {kLvl2, 60}, {kFine2, 8}, {kCut, 2000},
             {kRes, 22}, {kFenv, 25}, {kFDec, 600}, {kFSus, 40}, {kAtk, 5}, {kSus, 85}, {kRel, 400}, {kVmode, "Legato"},
             {kGlide, 100}, {kDrift, 35}, {kVintage, 40}, {kWobble, 30}, {kWobRate, 0.7}, {kFlutter, 20}});

    program("LEAD Fifth Lead", {{kOut, 3}, {kLvl2, 80}, {kSemi2, 7}, {kCut, 2200}, {kRes, 25}, {kFenv, 30}, {kFDec, 400},
             {kFSus, 40}, {kDrive, 30}, {kAtk, 3}, {kSus, 90}, {kRel, 300}, {kVmode, "Mono"}, {kGlide, 50},
             {kDrift, 15}});

    program("LEAD Screamer", {{kOut, 6}, {kLvl2, 80}, {kFine2, 15}, {kCut, 1400}, {kRes, 48}, {kDrive, 75}, {kFenv, 35},
             {kFDec, 500}, {kFSus, 50}, {kAtk, 2}, {kSus, 95}, {kRel, 250}, {kVmode, "Legato"}, {kGlide, 40},
             {kDrift, 15}, {kL1Rate, 6.0}, {kL1Delay, 300}},
            {M{"LFO 1", "Pitch", 0.5}, M{"Pressure", "Cutoff", 30}});

    program("LEAD Soft Flute", {{kOut, 7.5}, {kSaw1, 0}, {kPul1, 40}, {kPw1, 50}, {kLvl1, 60}, {kSub, 60}, {kSubWave, "Sine"},
             {kOct1, 1}, {kNoise, 14}, {kFtype, "LP 12"}, {kCut, 2200}, {kRes, 10}, {kAtk, 60}, {kSus, 85},
             {kRel, 250}, {kVmode, "Legato"}, {kGlide, 50}, {kDrift, 20}, {kL1Rate, 4.8}, {kL1Delay, 600}},
            {M{"LFO 1", "Pitch", 0.35}, M{"LFO 1", "Amp", -10}});

    program("LEAD Portamento", {{kOut, 4}, {kLvl2, 70}, {kFine2, -9}, {kSub, 30}, {kCut, 1800}, {kRes, 30}, {kFenv, 30},
             {kFDec, 700}, {kFSus, 35}, {kAtk, 5}, {kSus, 90}, {kRel, 400}, {kVmode, "Mono"}, {kGlide, 260},
             {kDrift, 20}});

    program("LEAD Bent Lead", {{kOut, 2}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 35}, {kLvl2, 70}, {kFine2, 20}, {kCut, 2400},
             {kRes, 20}, {kAtk, 4}, {kSus, 90}, {kRel, 450}, {kVmode, "Legato"}, {kGlide, 120}, {kDrift, 70},
             {kVintage, 60}, {kWobble, 15}, {kBend, 7}},
            {M{"Wander", "Pitch", 1.5}});

    program("LEAD PWM Lead", {{kOut, 2}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 40}, {kSub, 30}, {kCut, 2800}, {kRes, 15}, {kFenv, 20},
             {kFDec, 500}, {kFSus, 50}, {kAtk, 3}, {kSus, 90}, {kRel, 300}, {kVmode, "Legato"}, {kGlide, 60},
             {kDrift, 20}, {kL1Rate, 0.9}, {kL2Rate, 5.5}},
            {M{"LFO 1", "PW 1", 45}, M{"LFO 2", "Pitch", 0.3}});

    program("LEAD Sine Drift", {{kOut, 2.5}, {kSaw1, 0}, {kLvl1, 0}, {kSub, 100}, {kSubWave, "Sine"}, {kOct1, 1}, {kLvl2, 25},
             {kSaw2, 0}, {kPul2, 100}, {kPw2, 10}, {kOct2, 2}, {kCut, 3500}, {kAtk, 20}, {kSus, 90}, {kRel, 600},
             {kVmode, "Legato"}, {kGlide, 140}, {kDrift, 55}, {kVintage, 40}, {kWobble, 12}, {kEns, "I"},
             {kEnsMix, 50}});

    // ---------------------------------------------------------------- PLUCK

    program("PLUCK Bright Pluck", {{kOut, 3.5}, {kLvl2, 60}, {kFine2, 7}, {kCut, 1100}, {kRes, 25}, {kFenv, 50}, {kFDec, 240},
             {kFSus, 0}, {kKtrack, 50}, {kVelFilt, 50}, {kAtk, 1}, {kDec, 700}, {kSus, 0}, {kRel, 600}, {kDrift, 12},
             {kVintage, 25}, {kEns, "I"}, {kEnsMix, 50}});

    program("PLUCK Glass Pluck", {{kOut, -4.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 20}, {kLvl2, 40}, {kSemi2, 12}, {kSaw2, 0},
             {kPul2, 100}, {kFtype, "SVF"}, {kMorph, 55}, {kCut, 2200}, {kRes, 35}, {kFenv, 30}, {kFDec, 200},
             {kAtk, 1}, {kDec, 900}, {kSus, 0}, {kRel, 900}, {kDrift, 10}, {kEns, "I+II"}, {kEnsMix, 55}});

    // PLUCK Wood Pluck was here. The bank held 129 programs, one more than MIDI program change
    // reaches (0..127), and this was the one the bank already made under other names: 3.3 dB RMS
    // from POLY Dub Chord, 6.9 from POLY Rave Stab and 8.2 from STR Pizzicato on the measure in
    // the polish run's distinct.py, against a bank median of 10.0, and all three of its nearest
    // neighbours outside its own block.
    program("PLUCK Kalimba", {{kOut, -1}, {kSaw1, 0}, {kPul1, 0}, {kLvl1, 0}, {kSub, 100}, {kSubWave, "Sine"}, {kOct1, 1},
             {kLvl2, 18}, {kSemi2, 12}, {kSaw2, 0}, {kPul2, 100}, {kPw2, 15}, {kPmOsc, 25}, {kCut, 4000},
             {kAtk, 1}, {kDec, 900}, {kSus, 0}, {kRel, 800}, {kVelSens, 55}, {kDrift, 10}, {kVintage, 20}},
            {M{"Amp Env", "PolyMod", 60}});

    program("PLUCK Harp Haze", {{kOut, 0}, {kLvl2, 50}, {kFine2, 5}, {kFtype, "LP 12"}, {kCut, 1400}, {kFenv, 35}, {kFDec, 350},
             {kKtrack, 60}, {kAtk, 1}, {kDec, 2200}, {kSus, 0}, {kRel, 2200}, {kDrift, 18}, {kVintage, 30},
             {kEns, "I+II"}, {kEnsMix, 65}});

    program("PLUCK Muted", {{kOut, 0}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 45}, {kCut, 350}, {kRes, 15}, {kFenv, 40}, {kFDec, 90},
             {kKtrack, 70}, {kAtk, 1}, {kDec, 600}, {kSus, 0}, {kRel, 300}, {kVelSens, 50}, {kVintage, 20}});

    program("PLUCK Mallet", {{kOut, -1.5}, {kSaw1, 0}, {kPul1, 70}, {kPw1, 50}, {kSub, 50}, {kSubWave, "Sine"}, {kLvl2, 20},
             {kSemi2, 24}, {kSaw2, 0}, {kPul2, 100}, {kFtype, "LP 12"}, {kCut, 1800}, {kFenv, 25}, {kFDec, 120},
             {kAtk, 1}, {kDec, 1100}, {kSus, 0}, {kRel, 900}, {kVelSens, 55}, {kDrift, 10}, {kEns, "II"},
             {kEnsMix, 40}});

    program("PLUCK Koto Bend", {{kOut, 3}, {kSaw1, 30}, {kPul1, 80}, {kPw1, 15}, {kPmEnv, 4}, {kFDec, 200}, {kFtype, "LP 12"},
             {kCut, 1600}, {kRes, 20}, {kFenv, 30}, {kAtk, 1}, {kDec, 1200}, {kSus, 0}, {kRel, 900}, {kVelSens, 50},
             {kDrift, 15}, {kVintage, 30}});

    program("PLUCK Tape Pluck", {{kOut, 4}, {kLvl2, 55}, {kFine2, 8}, {kCut, 900}, {kRes, 20}, {kFenv, 45}, {kFDec, 280},
             {kHpf, 150}, {kAtk, 1}, {kDec, 1000}, {kSus, 0}, {kRel, 900}, {kDrift, 25}, {kVintage, 45}, {kWobble, 25},
             {kWobRate, 0.5}, {kFlutter, 20}});

    program("PLUCK Water Drop", {{kOut, 1.5}, {kSaw1, 0}, {kPul1, 0}, {kLvl1, 0}, {kSub, 100}, {kSubWave, "Sine"}, {kOct1, 1},
             {kPmEnv, 14}, {kFDec, 60}, {kFSus, 0}, {kCut, 6000}, {kAtk, 1}, {kDec, 400}, {kSus, 0}, {kRel, 500},
             {kVelSens, 55}, {kDrift, 15}, {kEns, "I"}, {kEnsMix, 50}});

    program("PLUCK Short Stab", {{kOut, -3.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 25}, {kLvl2, 60}, {kSemi2, 12}, {kSaw2, 0},
             {kPul2, 100}, {kPw2, 40}, {kFtype, "SVF"}, {kCut, 800}, {kRes, 45}, {kFenv, 50}, {kFDec, 140}, {kAtk, 1},
             {kDec, 550}, {kSus, 0}, {kRel, 250}, {kDrift, 10}, {kVintage, 20}, {kEns, "II"}, {kEnsMix, 40}});

    program("PLUCK Detuned Pluck", {{kOut, 1.5}, {kLvl2, 80}, {kFine2, -15}, {kUnison, 2}, {kDetune, 28}, {kCut, 1000},
             {kRes, 25}, {kFenv, 45}, {kFDec, 300}, {kAtk, 1}, {kDec, 900}, {kSus, 0}, {kRel, 800}, {kDrift, 30},
             {kVintage, 45}, {kEns, "II"}, {kEnsMix, 45}});

    // ---------------------------------------------------------------- TAPE: worn and wavering

    program("TAPE Faded Memory", {{kOut, -1}, {kLvl2, 60}, {kFine2, 9}, {kFtype, "LP 12"}, {kCut, 1600}, {kHpf, 200},
             {kAtk, 400}, {kRel, 2500}, {kDrift, 40}, {kVintage, 60}, {kWobble, 32}, {kWobRate, 0.38},
             {kFlutter, 22}, {kNoise, 6}, {kEns, "I"}, {kEnsMix, 55}});

    program("TAPE Warped Choir", {{kOut, -3.5}, {kLvl2, 70}, {kSemi2, 7}, {kFtype, "SVF"}, {kMorph, 40}, {kCut, 1200}, {kRes, 45},
             {kAtk, 800}, {kRel, 3000}, {kDrift, 45}, {kVintage, 50}, {kWobble, 40}, {kWobSync, "On"},
             {kWobDiv, "1/1"}, {kFlutter, 15}, {kEns, "I+II"}, {kEnsMix, 55}});

    program("TAPE Home Video", {{kOut, -1.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 35}, {kLvl2, 50}, {kOct2, 1}, {kSaw2, 0}, {kPul2, 70},
             {kFtype, "LP 12"}, {kCut, 2000}, {kHpf, 300}, {kAtk, 20}, {kDec, 1500}, {kSus, 60}, {kRel, 900},
             {kDrift, 35}, {kVintage, 55}, {kWobble, 28}, {kWobRate, 0.6}, {kFlutter, 35}, {kNoise, 8}});

    program("TAPE Summer Reel", {{kOut, -2}, {kLvl2, 70}, {kFine2, 7}, {kUnison, 2}, {kDetune, 14}, {kCut, 1400}, {kRes, 15},
             {kFenv, 20}, {kFAtk, 400}, {kFDec, 2000}, {kFSus, 50}, {kAtk, 250}, {kRel, 2000}, {kDrift, 35},
             {kVintage, 45}, {kWobble, 26}, {kWobRate, 0.32}, {kFlutter, 12}, {kEns, "I+II"}, {kEnsMix, 50}});

    program("TAPE Old Lullaby", {{kOut, -0.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 50}, {kSub, 40}, {kSubWave, "Sine"}, {kFtype, "LP 12"},
             {kCut, 1300}, {kHpf, 180}, {kAtk, 3}, {kDec, 1800}, {kSus, 20}, {kRel, 1500}, {kVelSens, 45},
             {kDrift, 30}, {kVintage, 50}, {kWobble, 35}, {kWobRate, 0.5}, {kFlutter, 18}, {kEns, "I"},
             {kEnsMix, 45}});

    program("TAPE Rewound", {{kOut, -1}, {kLvl2, 65}, {kFine2, -9}, {kCut, 1800}, {kRes, 18}, {kAtk, 200}, {kRel, 1500},
             {kDrift, 50}, {kVintage, 60}, {kWobble, 60}, {kWobSync, "On"}, {kWobDiv, "1/2"}, {kFlutter, 30},
             {kHpf, 160}});

    program("TAPE Dusty Keys", {{kOut, 5.5}, {kSaw1, 50}, {kPul1, 70}, {kPw1, 28}, {kCut, 850}, {kRes, 10}, {kFenv, 35},
             {kFDec, 800}, {kKtrack, 50}, {kHpf, 220}, {kAtk, 2}, {kDec, 2400}, {kSus, 20}, {kRel, 700},
             {kVelSens, 50}, {kDrift, 30}, {kVintage, 55}, {kWobble, 30}, {kWobRate, 0.45}, {kFlutter, 25},
             {kNoise, 5}});

    program("TAPE Chewed Strings", {{kOut, -1.5}, {kLvl2, 80}, {kFine2, 10}, {kFtype, "LP 12"}, {kCut, 2400}, {kHpf, 250},
             {kAtk, 600}, {kSus, 90}, {kRel, 2200}, {kDrift, 45}, {kVintage, 60}, {kWobble, 50}, {kWobRate, 0.28},
             {kFlutter, 40}, {kEns, "I+II"}, {kEnsMix, 60}});

    program("TAPE Sunbleached", {{kOut, 3.5}, {kPul1, 60}, {kPw1, 40}, {kLvl2, 55}, {kSemi2, 12}, {kFine2, 6}, {kCut, 1700},
             {kFtype, "LP 12"}, {kHpf, 280}, {kAtk, 900}, {kRel, 3200}, {kDrift, 40}, {kVintage, 55}, {kWobble, 22},
             {kWobRate, 0.25}, {kFlutter, 14}, {kNoise, 10}, {kEns, "Drift"}, {kEnsMix, 55}});

    program("TAPE Old Photo", {{kOut, 0}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 22}, {kLvl2, 40}, {kSemi2, 19}, {kSaw2, 0}, {kPul2, 100},
             {kFtype, "LP 12"}, {kCut, 1500}, {kHpf, 240}, {kFenv, 20}, {kFDec, 300}, {kAtk, 1}, {kDec, 1300},
             {kSus, 0}, {kRel, 1300}, {kDrift, 30}, {kVintage, 50}, {kWobble, 28}, {kFlutter, 25}, {kEns, "I"},
             {kEnsMix, 50}});

    // ---------------------------------------------------------------- FX

    program("FX Rising Storm", {{kOut, 10}, {kSaw1, 30}, {kNoise, 70}, {kCut, 200}, {kRes, 40}, {kFenv, 70}, {kFAtk, 3000},
             {kFDec, 4000}, {kFSus, 100}, {kAtk, 1800}, {kRel, 3000}, {kDrift, 40}, {kL2Rate, 0.3}, {kL2Shape, "Drift"},
             {kEns, "I+II"}, {kEnsMix, 60}},
            {M{"LFO 2", "Pan", 60}});

    program("FX Laser Drop", {{kOut, -1.5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 30}, {kPmEnv, 60}, {kFAtk, 1}, {kFDec, 700},
             {kFSus, 0}, {kCut, 3000}, {kRes, 35}, {kAtk, 1}, {kDec, 900}, {kSus, 0}, {kRel, 400}});

    program("FX Radio Static", {{kOut, -3}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 10}, {kNoise, 45}, {kFtype, "SVF"}, {kMorph, 55},
             {kCut, 1800}, {kRes, 60}, {kAtk, 5}, {kRel, 800}, {kDrift, 80}, {kVintage, 80}, {kFlutter, 60},
             {kL2Rate, 9.0}, {kL2Shape, "S&H"}},
            {M{"LFO 2", "Cutoff", 30}, M{"Jitter", "Pitch", 2}});

    program("FX Alien Choir", {{kOut, -4}, {kLvl2, 80}, {kSemi2, 6}, {kFtype, "SVF"}, {kMorph, 45}, {kCut, 900}, {kRes, 70},
             {kAtk, 1200}, {kRel, 3000}, {kDrift, 60}, {kL1Rate, 0.35}, {kL1Shape, "Drift"}, {kEns, "I+II"},
             {kEnsMix, 60}},
            {M{"LFO 1", "Cutoff", 25}, M{"LFO 1", "Morph", 35}, M{"Wander", "Pitch 2", 3}});

    program("FX Metal Rain", {{kOut, 5}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 50}, {kLvl2, 30}, {kSemi2, 11}, {kFine2, 30},
             {kO2Key, "Off"}, {kPmOsc, 60}, {kPmFilt, "On"}, {kCut, 2500}, {kRes, 30}, {kHpf, 400}, {kAtk, 1},
             {kDec, 600}, {kSus, 0}, {kRel, 700}, {kL2Rate, 7.0}, {kL2Shape, "S&H"}},
            {M{"LFO 2", "PolyMod", 40}, M{"Random", "Pitch", 2}});

    program("FX Glitch Chirp", {{kOut, 8}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 25}, {kSync, "On"}, {kLvl2, 80}, {kLvl1, 0},
             {kPmEnv, 45}, {kFDec, 120}, {kFSus, 0}, {kCut, 4000}, {kRes, 25}, {kAtk, 1}, {kDec, 500}, {kSus, 0},
             {kRel, 250}, {kL2Sync, "On"}, {kL2Div, "1/16"}, {kL2Shape, "S&H"}},
            {M{"LFO 2", "Pitch 2", 20}, M{"Jitter", "Cutoff", 10}});

    program("FX Low Drone", {{kOut, 1}, {kLvl2, 70}, {kO2Key, "Off"}, {kOct2, 0}, {kFine2, 4}, {kSub, 40}, {kSubWave, "Sine"},
             {kCut, 600}, {kRes, 35}, {kAtk, 2500}, {kRel, 5000}, {kDrift, 50}, {kVintage, 40}, {kWobble, 10},
             {kL2Rate, 0.05}, {kL2Shape, "Drift"}, {kEns, "Drift"}, {kEnsMix, 60}},
            {M{"LFO 2", "Cutoff", 35}});

    program("FX Siren Swell", {{kOut, -3}, {kSaw1, 0}, {kPul1, 100}, {kPw1, 40}, {kLvl2, 50}, {kSemi2, 7}, {kCut, 2000},
             {kRes, 30}, {kAtk, 1500}, {kRel, 2500}, {kDrift, 30}, {kL1Rate, 0.4}, {kL1Shape, "Triangle"},
             {kEns, "II"}, {kEnsMix, 50}},
            {M{"LFO 1", "Pitch", 8}, M{"LFO 1", "Cutoff", 20}});
}
