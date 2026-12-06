// ember_programs.h - Ember's factory bank: Init and 127 programs in nine categories.
//
// SPDX-License-Identifier: MIT
//
// Included once, at the end of Ember.cpp. Every program is the Init patch (the parameter
// defaults) with the parameters it lists changed, so a row names only what makes the sound and
// cannot be the wrong length. A program stops before the Viz values: Dice and Dice Mode belong
// to the player and keep their values across a program change.
//
// Each row starts with its Output: tests/level_bank.py measures every program (a bass line and
// a held C3, K-weighted) and rewrites those values so the bank plays at one loudness.
//
// The blocks: BASS (20) thick and round, SUB (10) under everything, ACID (16) resonant lines
// that slide and accent (play them with velocity 100 and above to accent), LEAD (20) singing
// and distorted, SYNC (12) Osc 2 synced and swept by the filter envelope, DRONE (12) slow and
// unstable, GROWL (14) driven and modulated at audio rate, PERC (11) pitched hits, FX (12).

namespace {
constexpr int kD16T = 3, kD16 = 4, kD8T = 5, kD8 = 7, kD8D = 9, kD4 = 10, kD2 = 13, kD1 = 15, kD2Bars = 16;
}

void Ember::addPrograms()
{
    program("Init", {});

    // BASS ---------------------------------------------------------------------------------
    program("BASS Coal Bass", {{kOutput, -3}, {kOct1, k16}, {kLevel1, 75}, {kOct2, k16}, {kLevel2, 60}, {kFine2, 6},
             {kCutoff, 420}, {kResonance, 22}, {kDrive, 25}, {kEnvAmt, 35}, {kFDecay, 380}, {kDrift, 18},
             {kSustain, 85}, {kRelease, 120}});
    program("BASS Low Ember", {{kOutput, -0.5f}, {kWave1, kPulse}, {kOct1, k16}, {kOct2, k32}, {kLevel2, 55},
             {kCutoff, 320}, {kResonance, 18}, {kEnvAmt, 30}, {kFDecay, 450}, {kDrift, 12}, {kKeyTrack, 30}});
    program("BASS Round Three", {{kOutput, -3}, {kOct1, k16}, {kLevel1, 70}, {kOct2, k16}, {kLevel2, 60}, {kFine2, -5},
             {kOct3, k32}, {kWave3, kSaw}, {kLevel3, 55}, {kCutoff, 520}, {kResonance, 10}, {kEnvAmt, 22},
             {kFDecay, 600}, {kDetune, 4}, {kDrift, 15}});
    program("BASS Woody", {{kOutput, -1.5f}, {kWave1, 50}, {kOct1, k16}, {kWave2, kPulse}, {kOct2, k16}, {kPw2, 35},
             {kLevel2, 45}, {kFilter, kSvf}, {kCutoff, 650}, {kResonance, 25}, {kEnvAmt, 28}, {kFDecay, 220},
             {kDecay, 700}, {kSustain, 55}, {kDrift, 10}});
    program("BASS Rubber", {{kOutput, -1}, {kOct1, k16}, {kFilter, kSvf}, {kCutoff, 380}, {kResonance, 55},
             {kEnvAmt, 50}, {kFDecay, 200}, {kGlide, 45}, {kGlideAuto, 1}, {kLegato, 1}, {kDrift, 12}});
    program("BASS Fat Fifth", {{kOutput, -2}, {kOct1, k16}, {kOct2, k16}, {kSemi2, 7}, {kLevel2, 55}, {kCutoff, 460},
             {kResonance, 15}, {kEnvAmt, 30}, {kFDecay, 400}, {kDrive, 20}, {kDrift, 15}});
    program("BASS Pluck Bass", {{kOutput, 4.5f}, {kOct1, k16}, {kCutoff, 240}, {kResonance, 30}, {kEnvAmt, 60},
             {kFDecay, 180}, {kDecay, 420}, {kSustain, 35}, {kRelease, 90}, {kVelFilter, 40}, {kDrift, 10}});
    program("BASS Drift Bass", {{kOutput, -1.5f}, {kOct1, k16}, {kOct2, k16}, {kLevel2, 70}, {kCutoff, 500},
             {kResonance, 20}, {kEnvAmt, 25}, {kFDecay, 700}, {kDrift, 48}, {kDetune, 10}, {kWobble, 10},
             {kWobRate, 0.4f}});
    program("BASS Square Thump", {{kOutput, 2}, {kWave1, kPulse}, {kOct1, k16}, {kCutoff, 330}, {kResonance, 25},
             {kEnvAmt, 45}, {kFDecay, 220}, {kDecay, 380}, {kSustain, 30}, {kDrive, 20}, {kDrift, 10}});
    program("BASS Hollow Width", {{kOutput, 2}, {kWave1, kPulse}, {kPw1, 25}, {kOct1, k16}, {kCutoff, 700},
             {kResonance, 15}, {kEnvAmt, 20}, {kLfoRate, 0.35f}, {kLfoPw, 35}, {kDrift, 20}});
    program("BASS Grit Bass", {{kOutput, 0.5f}, {kOct1, k16}, {kOct2, k16}, {kWave2, kPulse}, {kLevel2, 45},
             {kCutoff, 700}, {kResonance, 25}, {kDrive, 60}, {kFeedback, 30}, {kEnvAmt, 25}, {kFDecay, 300},
             {kDrift, 15}});
    program("BASS Velvet", {{kOutput, -1}, {kWave1, 20}, {kOct1, k16}, {kWave2, kTri}, {kOct2, k32}, {kLevel2, 40},
             {kFilter, kSvf}, {kCutoff, 900}, {kResonance, 10}, {kAttack, 6}, {kRelease, 250}, {kDrift, 22}});
    program("BASS Analog Punch", {{kOutput, -3}, {kOct1, k16}, {kWave2, kPulse}, {kOct2, k16}, {kLevel2, 50},
             {kCutoff, 380}, {kResonance, 30}, {kEnvAmt, 40}, {kFDecay, 260}, {kAccent, 50}, {kVelFilter, 45},
             {kVelSens, 50}, {kDrift, 12}});
    program("BASS Bend Slide", {{kOutput, 0}, {kOct1, k16}, {kOct2, k16}, {kLevel2, 50}, {kFine2, 8}, {kCutoff, 550},
             {kResonance, 25}, {kEnvAmt, 25}, {kGlide, 90}, {kLegato, 1}, {kBendRange, 7}, {kDrift, 15}});
    program("BASS Dark Matter", {{kOutput, -3}, {kOct1, k32}, {kOct2, k16}, {kLevel2, 60}, {kOct3, k16},
             {kWave3, kPulse}, {kLevel3, 45}, {kCutoff, 190}, {kResonance, 30}, {kDrive, 35}, {kEnvAmt, 20},
             {kFDecay, 900}, {kDrift, 25}});
    program("BASS Funk Pulse", {{kOutput, 5}, {kWave1, kPulse}, {kPw1, 35}, {kOct1, k16}, {kCutoff, 280},
             {kResonance, 38}, {kEnvAmt, 65}, {kFDecay, 150}, {kDecay, 300}, {kSustain, 45}, {kVelFilter, 50},
             {kVelSens, 45}});
    program("BASS Scream Bass", {{kOutput, -2.5f}, {kOct1, k16}, {kOct2, k16}, {kLevel2, 45}, {kFilter, kScream},
             {kCutoff, 400}, {kResonance, 50}, {kDrive, 30}, {kEnvAmt, 40}, {kFDecay, 320}, {kDrift, 15}});
    program("BASS Wobble Low", {{kOutput, -1.5f}, {kOct1, k16}, {kOct2, k16}, {kLevel2, 55}, {kFine2, -7},
             {kCutoff, 260}, {kResonance, 45}, {kDrive, 25}, {kLfoSync, 1}, {kLfoDiv, kD8}, {kLfoCut, 55}});
    program("BASS Tape Bass", {{kOutput, 2}, {kOct1, k16}, {kNoise, 6}, {kNoiseColor, kPink}, {kCutoff, 600},
             {kResonance, 18}, {kEnvAmt, 25}, {kFDecay, 500}, {kDrift, 30}, {kWobble, 25}, {kWobRate, 0.8f}});
    program("BASS Feedback Bass", {{kOutput, 2}, {kOct1, k16}, {kCutoff, 600}, {kResonance, 20}, {kFeedback, 60},
             {kDrive, 20}, {kEnvAmt, 25}, {kFDecay, 350}, {kDrift, 15}});

    // SUB ----------------------------------------------------------------------------------
    program("SUB Pure Sine", {{kOutput, -0.5f}, {kWave1, kSine}, {kOct1, k16}, {kCutoff, 2000}, {kResonance, 0},
             {kKeyTrack, 0}, {kRelease, 200}, {kVelSens, 15}});
    program("SUB Warm Tri", {{kOutput, 0}, {kWave1, kTri}, {kOct1, k16}, {kCutoff, 900}, {kResonance, 0},
             {kRelease, 200}, {kDrift, 8}});
    program("SUB Rounded Saw", {{kOutput, 5.5f}, {kOct1, k32}, {kWave2, kTri}, {kOct2, k16}, {kLevel2, 50},
             {kCutoff, 160}, {kResonance, 0}, {kKeyTrack, 60}, {kDrift, 10}});
    program("SUB Deep Pulse", {{kOutput, 5.5f}, {kWave1, kPulse}, {kOct1, k32}, {kCutoff, 130}, {kResonance, 5},
             {kKeyTrack, 70}, {kRelease, 180}});
    program("SUB Glide Sub", {{kOutput, 0}, {kWave1, kSine}, {kOct1, k16}, {kCutoff, 1500}, {kResonance, 0},
             {kGlide, 120}, {kGlideAuto, 1}, {kLegato, 1}, {kKeyTrack, 0}});
    program("SUB Drifting Sub", {{kOutput, 0}, {kWave1, kSine}, {kOct1, k16}, {kCutoff, 1500}, {kResonance, 0},
             {kDrift, 45}, {kWobble, 14}, {kWobRate, 0.3f}, {kRelease, 300}});
    program("SUB Driven Sine", {{kOutput, -1}, {kWave1, kSine}, {kOct1, k16}, {kCutoff, 420}, {kResonance, 10},
             {kDrive, 65}, {kEnvAmt, 15}, {kFDecay, 300}, {kDrift, 10}});
    program("SUB Long Boom", {{kOutput, 0.5f}, {kWave1, kSine}, {kOct1, k16}, {kCutoff, 1200}, {kResonance, 0},
             {kDecay, 1600}, {kSustain, 0}, {kRelease, 1200}, {kLevel2, 25}, {kWave2, kTri}, {kOct2, k8}});
    program("SUB Octave Stack", {{kOutput, -0.5f}, {kWave1, kSine}, {kOct1, k16}, {kWave2, kTri}, {kOct2, k32},
             {kLevel2, 50}, {kCutoff, 700}, {kResonance, 0}, {kDrift, 12}});
    program("SUB Felt Sub", {{kOutput, 0}, {kWave1, 18}, {kOct1, k16}, {kFilter, kSvf}, {kCutoff, 300},
             {kResonance, 15}, {kAttack, 12}, {kRelease, 260}, {kDrift, 15}});

    // ACID ---------------------------------------------------------------------------------
    program("ACID Classic Line", {{kOutput, -3.5f}, {kCutoff, 380}, {kResonance, 76}, {kEnvAmt, 60}, {kFDecay, 300},
             {kKeyTrack, 40}, {kAccent, 70}, {kGlide, 60}, {kGlideAuto, 1}, {kLegato, 1}, {kVelSens, 15},
             {kDrift, 8}});
    program("ACID Square Line", {{kOutput, -2}, {kWave1, kPulse}, {kCutoff, 360}, {kResonance, 74}, {kEnvAmt, 58},
             {kFDecay, 280}, {kKeyTrack, 40}, {kAccent, 70}, {kGlide, 60}, {kGlideAuto, 1}, {kLegato, 1},
             {kVelSens, 15}});
    program("ACID Scream Squelch", {{kOutput, -6}, {kFilter, kScream}, {kCutoff, 420}, {kResonance, 70},
             {kEnvAmt, 55}, {kFDecay, 260}, {kAccent, 75}, {kGlide, 55}, {kGlideAuto, 1}, {kLegato, 1},
             {kDrive, 20}, {kVelSens, 15}});
    program("ACID Rubber Acid", {{kOutput, -4.5f}, {kFilter, kSvf}, {kCutoff, 300}, {kResonance, 85}, {kEnvAmt, 65},
             {kFDecay, 240}, {kAccent, 65}, {kGlide, 70}, {kGlideAuto, 1}, {kLegato, 1}, {kVelSens, 15}});
    program("ACID Drunk Line", {{kOutput, -3}, {kCutoff, 400}, {kResonance, 72}, {kEnvAmt, 55}, {kFDecay, 320},
             {kAccent, 60}, {kGlide, 80}, {kGlideAuto, 1}, {kLegato, 1}, {kDrift, 40}, {kWobble, 18},
             {kWobRate, 1.3f}, {kVelSens, 15}});
    program("ACID Driven Acid", {{kOutput, -2}, {kCutoff, 450}, {kResonance, 70}, {kDrive, 60}, {kFeedback, 30},
             {kEnvAmt, 55}, {kFDecay, 280}, {kAccent, 70}, {kGlide, 55}, {kGlideAuto, 1}, {kLegato, 1},
             {kVelSens, 15}});
    program("ACID Fast Snap", {{kOutput, -2}, {kCutoff, 300}, {kResonance, 80}, {kEnvAmt, 80}, {kFDecay, 120},
             {kAccent, 80}, {kDecay, 900}, {kSustain, 60}, {kGlide, 45}, {kGlideAuto, 1}, {kLegato, 1},
             {kVelSens, 15}});
    program("ACID Long Sweep", {{kOutput, -2}, {kCutoff, 320}, {kResonance, 72}, {kEnvAmt, 45}, {kFDecay, 1200},
             {kAccent, 55}, {kGlide, 70}, {kGlideAuto, 1}, {kLegato, 1}, {kVelSens, 15}, {kDrift, 10}});
    program("ACID Stepped Acid", {{kOutput, -3}, {kCutoff, 420}, {kResonance, 75}, {kEnvAmt, 45}, {kFDecay, 250},
             {kAccent, 60}, {kLfoSync, 1}, {kLfoDiv, kD16}, {kLfoShape, Lfo::SampleHold}, {kLfoCut, 30},
             {kGlide, 50}, {kGlideAuto, 1}, {kLegato, 1}, {kVelSens, 15}});
    program("ACID Hollow Acid", {{kOutput, -3.5f}, {kWave1, kPulse}, {kPw1, 30}, {kCutoff, 400}, {kResonance, 68},
             {kEnvAmt, 55}, {kFDecay, 300}, {kAccent, 65}, {kGlide, 60}, {kGlideAuto, 1}, {kLegato, 1},
             {kVelSens, 15}});
    program("ACID Chewy", {{kOutput, -4.5f}, {kFilter, kScream}, {kCutoff, 350}, {kResonance, 62}, {kDrive, 45},
             {kEnvAmt, 60}, {kFDecay, 220}, {kAccent, 85}, {kGlide, 60}, {kGlideAuto, 1}, {kLegato, 1},
             {kVelSens, 15}});
    program("ACID Low Acid", {{kOutput, -1.5f}, {kOct1, k16}, {kCutoff, 240}, {kResonance, 80}, {kEnvAmt, 62},
             {kFDecay, 330}, {kAccent, 70}, {kGlide, 65}, {kGlideAuto, 1}, {kLegato, 1}, {kVelSens, 15}});
    program("ACID Bright Acid", {{kOutput, -1}, {kCutoff, 900}, {kResonance, 70}, {kEnvAmt, 40}, {kFDecay, 260},
             {kAccent, 60}, {kGlide, 50}, {kGlideAuto, 1}, {kLegato, 1}, {kVelSens, 15}});
    program("ACID Feedback Acid", {{kOutput, 1.5f}, {kCutoff, 380}, {kResonance, 66}, {kFeedback, 55}, {kEnvAmt, 58},
             {kFDecay, 300}, {kAccent, 70}, {kGlide, 60}, {kGlideAuto, 1}, {kLegato, 1}, {kVelSens, 15}});
    program("ACID Detuned Acid", {{kOutput, -4}, {kLevel1, 65}, {kLevel2, 60}, {kFine2, 12}, {kCutoff, 380},
             {kResonance, 72}, {kEnvAmt, 58}, {kFDecay, 290}, {kAccent, 65}, {kGlide, 60}, {kGlideAuto, 1},
             {kLegato, 1}, {kVelSens, 15}, {kDrift, 15}});
    program("ACID Slide Lead", {{kOutput, -2.5f}, {kOct1, k4}, {kCutoff, 700}, {kResonance, 70}, {kEnvAmt, 50},
             {kFDecay, 350}, {kAccent, 65}, {kGlide, 90}, {kGlideAuto, 1}, {kLegato, 1}, {kVelSens, 15},
             {kKeyTrack, 60}});

    // LEAD ---------------------------------------------------------------------------------
    program("LEAD Ember Lead", {{kOutput, -2}, {kLevel1, 70}, {kLevel2, 65}, {kFine2, 8}, {kCutoff, 2400},
             {kResonance, 25}, {kEnvAmt, 20}, {kFDecay, 800}, {kFSustain, 40}, {kLegato, 1}, {kGlide, 60},
             {kGlideAuto, 1}, {kDrift, 20}, {kRelease, 300}});
    program("LEAD Singing Saw", {{kOutput, 1}, {kLevel1, 70}, {kOct2, k4}, {kLevel2, 35}, {kCutoff, 2000},
             {kResonance, 35}, {kEnvAmt, 15}, {kFSustain, 50}, {kLegato, 1}, {kGlide, 80}, {kGlideAuto, 1},
             {kAttack, 8}, {kRelease, 350}, {kDrift, 18}, {kWheelAmt, 35}});
    program("LEAD Square Lead", {{kOutput, -1.5f}, {kWave1, kPulse}, {kFilter, kSvf}, {kCutoff, 3000},
             {kResonance, 20}, {kEnvAmt, 15}, {kFSustain, 50}, {kLegato, 1}, {kGlide, 50}, {kGlideAuto, 1},
             {kRelease, 250}, {kDrift, 12}});
    program("LEAD Thin PWM", {{kOutput, 2}, {kWave1, kPulse}, {kPw1, 30}, {kCutoff, 3500}, {kResonance, 15},
             {kLfoRate, 4.2f}, {kLfoPw, 40}, {kLegato, 1}, {kGlide, 40}, {kRelease, 250}, {kDrift, 15}});
    program("LEAD Fifth Lead", {{kOutput, 0}, {kLevel1, 70}, {kSemi2, 7}, {kLevel2, 55}, {kCutoff, 2600},
             {kResonance, 30}, {kEnvAmt, 20}, {kFDecay, 500}, {kFSustain, 40}, {kLegato, 1}, {kGlide, 70},
             {kGlideAuto, 1}, {kDrift, 15}});
    program("LEAD Distorted", {{kOutput, 3}, {kLevel2, 60}, {kFine2, -9}, {kCutoff, 3200}, {kResonance, 30},
             {kDrive, 80}, {kFeedback, 40}, {kEnvAmt, 15}, {kFSustain, 60}, {kLegato, 1}, {kGlide, 50},
             {kGlideAuto, 1}, {kDrift, 22}, {kRelease, 280}});
    program("LEAD Screamer", {{kOutput, -0.5f}, {kWave2, kPulse}, {kLevel2, 50}, {kFilter, kScream}, {kCutoff, 1800},
             {kResonance, 60}, {kDrive, 55}, {kEnvAmt, 25}, {kFDecay, 600}, {kFSustain, 40}, {kLegato, 1},
             {kGlide, 60}, {kGlideAuto, 1}, {kDrift, 18}});
    program("LEAD Soft Sine", {{kOutput, -1.5f}, {kWave1, 12}, {kWave2, kTri}, {kOct2, k4}, {kLevel2, 25},
             {kCutoff, 5000}, {kResonance, 0}, {kAttack, 25}, {kRelease, 450}, {kLegato, 1}, {kGlide, 90},
             {kGlideAuto, 1}, {kWheelAmt, 30}, {kDrift, 25}});
    program("LEAD Long Glide", {{kOutput, -1.5f}, {kLevel2, 55}, {kFine2, 6}, {kCutoff, 2200}, {kResonance, 30},
             {kEnvAmt, 15}, {kFSustain, 50}, {kLegato, 1}, {kGlide, 260}, {kRelease, 300}, {kDrift, 18}});
    program("LEAD Wobbly Lead", {{kOutput, -1}, {kWave1, kPulse}, {kPw1, 40}, {kLevel2, 50}, {kCutoff, 2300},
             {kResonance, 25}, {kWobble, 32}, {kWobRate, 2.8f}, {kDrift, 45}, {kLegato, 1}, {kGlide, 50},
             {kRelease, 300}});
    program("LEAD Octave Lead", {{kOutput, -0.5f}, {kLevel1, 70}, {kOct2, k4}, {kLevel2, 50}, {kFine2, 4},
             {kCutoff, 2800}, {kResonance, 25}, {kEnvAmt, 20}, {kFDecay, 700}, {kFSustain, 45}, {kLegato, 1},
             {kGlide, 55}, {kGlideAuto, 1}, {kDrift, 15}});
    program("LEAD Brass Lead", {{kOutput, -3}, {kLevel2, 65}, {kFine2, 7}, {kCutoff, 900}, {kResonance, 15},
             {kEnvAmt, 40}, {kFAttack, 70}, {kFDecay, 600}, {kFSustain, 50}, {kAttack, 18}, {kRelease, 250},
             {kLegato, 1}, {kGlide, 30}, {kDrift, 15}});
    program("LEAD Whistle", {{kOutput, -1}, {kWave1, kSine}, {kOct1, k4}, {kCutoff, 6000}, {kResonance, 0},
             {kLfoRate, 5.6f}, {kLfoPitch, 0.12f}, {kAttack, 30}, {kRelease, 350}, {kLegato, 1}, {kGlide, 70},
             {kDrift, 20}});
    program("LEAD Reed", {{kOutput, 1}, {kWave1, kPulse}, {kPw1, 18}, {kFilter, kSvf}, {kCutoff, 1800},
             {kResonance, 30}, {kEnvAmt, 15}, {kFSustain, 50}, {kAttack, 10}, {kLegato, 1}, {kGlide, 40},
             {kDrift, 15}});
    program("LEAD Thick Unison", {{kOutput, -2.5f}, {kLevel1, 60}, {kLevel2, 60}, {kWave3, kSaw}, {kLevel3, 60},
             {kDetune, 16}, {kCutoff, 2600}, {kResonance, 20}, {kEnvAmt, 15}, {kFSustain, 50}, {kLegato, 1},
             {kGlide, 50}, {kGlideAuto, 1}, {kDrift, 25}});
    program("LEAD Hard Lead", {{kOutput, -5.5f}, {kWave2, kPulse}, {kLevel2, 60}, {kCutoff, 2500}, {kResonance, 40},
             {kDrive, 40}, {kEnvAmt, 25}, {kFDecay, 400}, {kFSustain, 40}, {kLegato, 1}, {kGlide, 40},
             {kDrift, 12}});
    program("LEAD Feedback Lead", {{kOutput, 0.5f}, {kLevel2, 50}, {kFine2, 5}, {kCutoff, 2000}, {kResonance, 30},
             {kFeedback, 70}, {kEnvAmt, 20}, {kFSustain, 50}, {kLegato, 1}, {kGlide, 60}, {kGlideAuto, 1},
             {kDrift, 20}});
    program("LEAD Breath Lead", {{kOutput, 1}, {kNoise, 14}, {kNoiseColor, kPink}, {kCutoff, 2200},
             {kResonance, 25}, {kEnvAmt, 20}, {kFAttack, 40}, {kFSustain, 50}, {kAttack, 20}, {kRelease, 350},
             {kLegato, 1}, {kGlide, 60}, {kDrift, 20}});
    program("LEAD Tri Lead", {{kOutput, 0.5f}, {kWave1, kTri}, {kWave2, kTri}, {kOct2, k4}, {kLevel2, 30},
             {kCutoff, 4500}, {kResonance, 15}, {kLegato, 1}, {kGlide, 90}, {kGlideAuto, 1}, {kRelease, 300},
             {kDrift, 15}});
    program("LEAD Wide Bend", {{kOutput, -2}, {kLevel2, 55}, {kFine2, -6}, {kCutoff, 2400}, {kResonance, 30},
             {kEnvAmt, 20}, {kFSustain, 50}, {kBendRange, 12}, {kLegato, 1}, {kGlide, 120}, {kDrift, 15}});

    // SYNC ---------------------------------------------------------------------------------
    program("SYNC Classic Sweep", {{kOutput, 0.5f}, {kLevel1, 0}, {kLevel2, 80}, {kSync, 1}, {kEnvPitch2, 24},
             {kCutoff, 3200}, {kResonance, 15}, {kEnvAmt, 15}, {kFDecay, 600}, {kFSustain, 15}, {kDrift, 10}});
    program("SYNC Sync Lead", {{kOutput, 0.5f}, {kLevel1, 35}, {kLevel2, 70}, {kSemi2, 7}, {kSync, 1},
             {kEnvPitch2, 12}, {kCutoff, 3000}, {kResonance, 20}, {kFDecay, 900}, {kFSustain, 30}, {kLegato, 1},
             {kGlide, 60}, {kGlideAuto, 1}, {kDrift, 15}});
    program("SYNC Tearing", {{kOutput, -2.5f}, {kLevel1, 0}, {kLevel2, 80}, {kSync, 1}, {kEnvPitch2, 36},
             {kCutoff, 2600}, {kResonance, 25}, {kDrive, 50}, {kFDecay, 250}, {kFSustain, 10}, {kDrift, 12}});
    program("SYNC Rising Sync", {{kOutput, 1}, {kLevel1, 0}, {kLevel2, 80}, {kSync, 1}, {kEnvPitch2, 30},
             {kCutoff, 2800}, {kResonance, 20}, {kFAttack, 450}, {kFDecay, 900}, {kFSustain, 30}, {kDrift, 12}});
    program("SYNC Brass Sync", {{kOutput, 0}, {kLevel1, 55}, {kLevel2, 60}, {kSync, 1}, {kSemi2, 5},
             {kEnvPitch2, 10}, {kCutoff, 1400}, {kResonance, 15}, {kEnvAmt, 30}, {kFAttack, 40}, {kFDecay, 700},
             {kFSustain, 40}, {kAttack, 12}, {kDrift, 15}});
    program("SYNC Square Sync", {{kOutput, 1.5f}, {kLevel1, 0}, {kWave2, kPulse}, {kPw2, 40}, {kLevel2, 75},
             {kSync, 1}, {kEnvPitch2, 20}, {kCutoff, 3000}, {kResonance, 20}, {kFDecay, 500}, {kFSustain, 20}});
    program("SYNC Drifting Sync", {{kOutput, 1.5f}, {kLevel1, 0}, {kLevel2, 75}, {kSync, 1}, {kSemi2, 5},
             {kFine2, 30}, {kCutoff, 2400}, {kResonance, 20}, {kDrift, 65}, {kDetune, 30}, {kWobble, 12},
             {kWobRate, 0.3f}, {kRelease, 400}});
    program("SYNC Breathing", {{kOutput, 2.5f}, {kLevel1, 0}, {kLevel2, 75}, {kSync, 1}, {kSemi2, 9},
             {kCutoff, 2000}, {kResonance, 25}, {kO3Lo, 1}, {kWave3, kSine}, {kO3Cut, 25}, {kO3Wave, 30},
             {kDrift, 25}, {kAttack, 60}, {kRelease, 500}});
    program("SYNC Bass Sync", {{kOutput, 0}, {kOct1, k16}, {kLevel1, 45}, {kOct2, k16}, {kLevel2, 70}, {kSync, 1},
             {kEnvPitch2, 18}, {kCutoff, 900}, {kResonance, 25}, {kEnvAmt, 25}, {kFDecay, 200}, {kDrift, 10}});
    program("SYNC Feedback Sync", {{kOutput, 3.5f}, {kLevel1, 0}, {kLevel2, 75}, {kSync, 1}, {kEnvPitch2, 20},
             {kCutoff, 2400}, {kResonance, 20}, {kFeedback, 55}, {kFDecay, 450}, {kFSustain, 20}, {kDrift, 12}});
    program("SYNC Scream Sync", {{kOutput, -2}, {kLevel1, 0}, {kLevel2, 75}, {kSync, 1}, {kEnvPitch2, 24},
             {kFilter, kScream}, {kCutoff, 1600}, {kResonance, 55}, {kDrive, 35}, {kEnvAmt, 20}, {kFDecay, 400},
             {kFSustain, 20}});
    program("SYNC Wheel Sweep", {{kOutput, 1}, {kLevel1, 30}, {kLevel2, 70}, {kSync, 1}, {kSemi2, 12},
             {kEnvPitch2, -10}, {kCutoff, 1200}, {kResonance, 30}, {kWheelDest, kWheelCutoff}, {kWheelAmt, 70},
             {kFDecay, 800}, {kFSustain, 50}, {kLegato, 1}, {kGlide, 40}});

    // DRONE --------------------------------------------------------------------------------
    program("DRONE Embers Glow", {{kOutput, -1}, {kLevel1, 65}, {kLevel2, 60}, {kWave3, kSaw}, {kOct3, k16},
             {kLevel3, 55}, {kDetune, 12}, {kCutoff, 600}, {kResonance, 30}, {kLfoRate, 0.08f},
             {kLfoShape, Lfo::Drift}, {kLfoCut, 25}, {kDrift, 50}, {kAttack, 1500}, {kRelease, 4000}});
    program("DRONE Coal Seam", {{kOutput, -2}, {kWave1, kPulse}, {kOct2, k32}, {kLevel2, 60}, {kFilter, kSvf},
             {kCutoff, 420}, {kResonance, 50}, {kO3Lo, 1}, {kWave3, kSine}, {kO3Cut, 30}, {kDrift, 40},
             {kAttack, 1200}, {kRelease, 3500}});
    program("DRONE Ash Cloud", {{kOutput, -0.5f}, {kWave1, kTri}, {kLevel1, 50}, {kNoise, 35}, {kNoiseColor, kPink},
             {kCutoff, 320}, {kResonance, 62}, {kKeyTrack, 100}, {kWobble, 30}, {kWobRate, 0.25f}, {kDrift, 45},
             {kAttack, 2000}, {kRelease, 4500}});
    program("DRONE Slow Burn", {{kOutput, 0.5f}, {kLevel2, 55}, {kFine2, 9}, {kCutoff, 500}, {kResonance, 35},
             {kFeedback, 60}, {kDrive, 40}, {kLfoRate, 0.05f}, {kLfoCut, 40}, {kDrift, 40}, {kAttack, 2500},
             {kRelease, 5000}});
    program("DRONE Furnace", {{kOutput, 1}, {kOct1, k32}, {kOct2, k16}, {kLevel2, 60}, {kWave3, kSaw}, {kLevel3, 50},
             {kFilter, kScream}, {kCutoff, 700}, {kResonance, 40}, {kDrive, 50}, {kDrift, 40}, {kDetune, 8},
             {kAttack, 900}, {kRelease, 3000}});
    program("DRONE Tape Hum", {{kOutput, -2}, {kWave2, kPulse}, {kLevel2, 50}, {kNoise, 10}, {kNoiseColor, kPink},
             {kCutoff, 900}, {kResonance, 20}, {kWobble, 40}, {kWobRate, 0.4f}, {kDrift, 60}, {kAttack, 1000},
             {kRelease, 3000}});
    program("DRONE Fifths Beat", {{kOutput, 0.5f}, {kLevel1, 60}, {kSemi2, 7}, {kLevel2, 55}, {kWave3, kSaw},
             {kOct3, k16}, {kLevel3, 50}, {kDetune, 20}, {kCutoff, 800}, {kResonance, 25}, {kDrift, 35},
             {kAttack, 1800}, {kRelease, 4000}});
    program("DRONE Hollow Wind", {{kOutput, 11}, {kWave1, kTri}, {kOct1, k16}, {kLevel1, 30}, {kNoise, 100}, {kCutoff, 900}, {kResonance, 74},
             {kKeyTrack, 100}, {kLfoRate, 0.12f}, {kLfoShape, Lfo::Drift}, {kLfoCut, 30}, {kAttack, 1500},
             {kRelease, 4000}});
    program("DRONE Organ Smoke", {{kOutput, -1.5f}, {kWave1, kSine}, {kWave2, kTri}, {kOct2, k4}, {kLevel2, 45},
             {kWave3, kSine}, {kOct3, k16}, {kLevel3, 55}, {kCutoff, 2500}, {kResonance, 10}, {kDrift, 35},
             {kWobble, 10}, {kAttack, 800}, {kRelease, 2500}});
    program("DRONE Dark Pulse", {{kOutput, 1}, {kWave1, kPulse}, {kOct1, k16}, {kWave2, kPulse}, {kLevel2, 50},
             {kFine2, 5}, {kCutoff, 400}, {kResonance, 30}, {kLfoRate, 0.2f}, {kLfoPw, 50}, {kDrift, 30},
             {kAttack, 1500}, {kRelease, 3500}});
    program("DRONE Osc3 Throb", {{kOutput, -1}, {kLevel2, 55}, {kFine2, -8}, {kCutoff, 500}, {kResonance, 45},
             {kO3Lo, 1}, {kWave3, kTri}, {kOct3, k2}, {kO3Cut, 40}, {kDrift, 30}, {kAttack, 1000},
             {kRelease, 3000}});
    program("DRONE Cinders", {{kOutput, 1.5f}, {kWave1, kTri}, {kWave3, kSine}, {kOct3, k4}, {kSemi3, 7},
             {kFm31, 30}, {kCutoff, 1500}, {kResonance, 20}, {kDrift, 70}, {kWobble, 15}, {kAttack, 1200},
             {kRelease, 4000}});

    // GROWL --------------------------------------------------------------------------------
    program("GROWL Gravel Throat", {{kOutput, 3}, {kOct1, k16}, {kFilter, kScream}, {kCutoff, 500},
             {kResonance, 60}, {kDrive, 70}, {kWave3, kSine}, {kOct3, k16}, {kSemi3, 7}, {kO3Cut, 40},
             {kDrift, 15}});
    program("GROWL Beast", {{kOutput, 5}, {kOct1, k16}, {kOct2, k16}, {kLevel2, 60}, {kFine2, 9}, {kCutoff, 600},
             {kResonance, 50}, {kFeedback, 60}, {kDrive, 60}, {kLfoRate, 6}, {kLfoCut, 25}, {kDrift, 15}});
    program("GROWL Metal Jaw", {{kOutput, -1}, {kOct1, k16}, {kWave3, kSine}, {kOct3, k16}, {kSemi3, 7},
             {kFm31, 60}, {kFilter, kScream}, {kCutoff, 800}, {kResonance, 50}, {kDrive, 40}, {kEnvAmt, 25},
             {kFDecay, 400}});
    program("GROWL Snarl", {{kOutput, 5.5f}, {kWave1, kPulse}, {kPw1, 15}, {kOct1, k16}, {kFilter, kScream},
             {kCutoff, 450}, {kResonance, 70}, {kDrive, 80}, {kEnvAmt, 50}, {kFDecay, 300}, {kDrift, 12}});
    program("GROWL Wah Growl", {{kOutput, -3}, {kOct1, k16}, {kOct2, k16}, {kLevel2, 55}, {kCutoff, 500},
             {kResonance, 62}, {kDrive, 40}, {kLfoSync, 1}, {kLfoDiv, kD16}, {kLfoShape, Lfo::Triangle},
             {kLfoCut, 60}});
    program("GROWL Bite", {{kOutput, -6.5f}, {kOct1, k16}, {kWave2, kPulse}, {kOct2, k16}, {kLevel2, 50},
             {kCutoff, 300}, {kResonance, 45}, {kDrive, 60}, {kEnvAmt, 70}, {kFDecay, 160}, {kAccent, 80},
             {kVelSens, 40}});
    program("GROWL Engine", {{kOutput, -2.5f}, {kOct1, k16}, {kLevel2, 50}, {kOct2, k16}, {kCutoff, 600},
             {kResonance, 40}, {kDrive, 50}, {kWave3, kSaw}, {kOct3, k32}, {kO3Key, 0}, {kO3Cut, 50},
             {kDrift, 20}});
    program("GROWL Distort Chew", {{kOutput, 7.5f}, {kOct1, k16}, {kCutoff, 700}, {kResonance, 40}, {kFeedback, 90},
             {kDrive, 90}, {kEnvAmt, 30}, {kFDecay, 300}, {kDrift, 15}});
    program("GROWL Sub Snarl", {{kOutput, 1}, {kOct1, k32}, {kOct2, k16}, {kLevel2, 65}, {kFilter, kScream},
             {kCutoff, 350}, {kResonance, 50}, {kDrive, 55}, {kEnvAmt, 35}, {kFDecay, 350}});
    program("GROWL Talk Box", {{kOutput, -1}, {kOct1, k16}, {kWave3, kSine}, {kOct3, k16}, {kSemi3, 5},
             {kO3Wave, 60}, {kCutoff, 700}, {kResonance, 55}, {kDrive, 35}, {kLfoRate, 3.5f}, {kLfoCut, 30}});
    program("GROWL Ripper", {{kOutput, -1}, {kOct1, k16}, {kLevel1, 30}, {kOct2, k16}, {kLevel2, 75}, {kSync, 1},
             {kEnvPitch2, 20}, {kCutoff, 900}, {kResonance, 40}, {kDrive, 65}, {kEnvAmt, 30}, {kFDecay, 250}});
    program("GROWL Rust", {{kOutput, 0}, {kOct1, k16}, {kNoise, 20}, {kFilter, kScream}, {kCutoff, 500},
             {kResonance, 70}, {kDrive, 45}, {kWobble, 20}, {kWobRate, 1.5f}, {kDrift, 30}});
    program("GROWL Vowel Grind", {{kOutput, -6.5f}, {kOct1, k16}, {kOct2, k16}, {kLevel2, 55}, {kFilter, kSvf},
             {kCutoff, 700}, {kResonance, 80}, {kDrive, 50}, {kLfoSync, 1}, {kLfoDiv, kD8},
             {kLfoShape, Lfo::SampleHold}, {kLfoCut, 50}});
    program("GROWL Hellfire", {{kOutput, 9.5f}, {kOct1, k16}, {kLevel2, 60}, {kFine2, 11}, {kWave3, kSaw},
             {kOct3, k32}, {kLevel3, 55}, {kFilter, kScream}, {kCutoff, 800}, {kResonance, 50}, {kDrive, 85},
             {kFeedback, 55}, {kDrift, 20}});

    // PERC ---------------------------------------------------------------------------------
    program("PERC Ember Tom", {{kOutput, 3.5f}, {kLevel1, 0}, {kWave2, kSine}, {kLevel2, 80}, {kEnvPitch2, 12},
             {kFDecay, 180}, {kCutoff, 4000}, {kResonance, 0}, {kDecay, 420}, {kSustain, 0}, {kRelease, 400},
             {kVelSens, 50}});
    program("PERC Zap", {{kOutput, 4}, {kLevel1, 0}, {kLevel2, 100}, {kEnvPitch2, 36}, {kFDecay, 110},
             {kCutoff, 3000}, {kResonance, 30}, {kEnvAmt, 30}, {kDecay, 320}, {kSustain, 0}, {kRelease, 200}});
    program("PERC Kick Coal", {{kOutput, -0.5f}, {kLevel1, 0}, {kWave2, kSine}, {kOct2, k16}, {kLevel2, 85},
             {kEnvPitch2, 24}, {kFDecay, 60}, {kCutoff, 1500}, {kResonance, 0}, {kDrive, 40}, {kDecay, 520},
             {kSustain, 0}, {kRelease, 400}, {kKeyTrack, 0}});
    program("PERC Snap Noise", {{kOutput, 7}, {kLevel1, 0}, {kWave2, kTri}, {kLevel2, 80}, {kEnvPitch2, 14},
             {kNoise, 100}, {kCutoff, 2800}, {kResonance, 20}, {kEnvAmt, 35}, {kFDecay, 100}, {kDecay, 230},
             {kSustain, 0}, {kRelease, 120}});
    program("PERC Metal Tick", {{kOutput, 6}, {kWave1, kSine}, {kWave3, kSine}, {kOct3, k2}, {kSemi3, 5},
             {kFm31, 85}, {kLevel1, 100}, {kCutoff, 5000}, {kResonance, 20}, {kDecay, 220}, {kSustain, 0},
             {kRelease, 200}});
    program("PERC Blip", {{kOutput, 5.5f}, {kWave1, kSine}, {kOct1, k4}, {kLevel1, 100}, {kCutoff, 6000}, {kResonance, 0},
             {kDecay, 160}, {kSustain, 0}, {kRelease, 140}, {kEnvAmt, 20}, {kFDecay, 60}});
    program("PERC Wood Block", {{kOutput, 3.5f}, {kWave1, kTri}, {kLevel1, 100}, {kWave3, kSine}, {kOct3, k4}, {kFm31, 40},
             {kFilter, kSvf}, {kCutoff, 1200}, {kResonance, 60}, {kKeyTrack, 100}, {kDecay, 190}, {kSustain, 0},
             {kRelease, 160}});
    program("PERC Resonant Ping", {{kOutput, 3.5f}, {kWave1, kTri}, {kOct1, k4}, {kLevel1, 100}, {kNoise, 25},
             {kCutoff, 900}, {kResonance, 86}, {kKeyTrack, 100}, {kEnvAmt, 45}, {kFDecay, 70}, {kDecay, 380},
             {kSustain, 0}, {kRelease, 300}, {kVelSens, 50}});
    program("PERC Sync Hit", {{kOutput, 7}, {kLevel1, 0}, {kLevel2, 80}, {kSync, 1}, {kEnvPitch2, 30},
             {kFDecay, 160}, {kCutoff, 3500}, {kResonance, 20}, {kDecay, 220}, {kSustain, 0}, {kRelease, 200}});
    program("PERC Feedback Pop", {{kOutput, 8}, {kOct1, k16}, {kCutoff, 900}, {kResonance, 30}, {kFeedback, 50},
             {kDrive, 50}, {kEnvAmt, 50}, {kFDecay, 90}, {kDecay, 250}, {kSustain, 0}, {kRelease, 200}});
    program("PERC Rising Zap", {{kOutput, 8}, {kLevel1, 0}, {kLevel2, 80}, {kEnvPitch2, -24}, {kFDecay, 200},
             {kCutoff, 2500}, {kResonance, 35}, {kDecay, 300}, {kSustain, 0}, {kRelease, 250}});

    // FX -----------------------------------------------------------------------------------
    program("FX Siren", {{kOutput, 0.5f}, {kWave1, kTri}, {kO3Lo, 1}, {kWave3, kSine}, {kOct3, k4}, {kO3Key, 0},
             {kO3Pitch, 7}, {kCutoff, 4000}, {kResonance, 10}});
    program("FX Laser", {{kOutput, 3}, {kLevel1, 0}, {kLevel2, 80}, {kEnvPitch2, 48}, {kFDecay, 350},
             {kCutoff, 5000}, {kResonance, 25}, {kDecay, 500}, {kSustain, 0}, {kRelease, 300}});
    program("FX Rising Smoke", {{kOutput, 8}, {kLevel1, 0}, {kNoise, 100}, {kNoiseColor, kPink}, {kCutoff, 200},
             {kResonance, 60}, {kEnvAmt, 70}, {kFAttack, 3000}, {kFDecay, 3000}, {kFSustain, 60}, {kAttack, 800},
             {kRelease, 2500}});
    program("FX Random Bleeps", {{kOutput, 1.5f}, {kWave1, kPulse}, {kCutoff, 2500}, {kResonance, 40},
             {kLfoSync, 1}, {kLfoDiv, kD16}, {kLfoShape, Lfo::SampleHold}, {kLfoPitch, 12}, {kLfoCut, 20}});
    program("FX Feedback Howl", {{kOutput, 6}, {kLevel1, 40}, {kCutoff, 1200}, {kResonance, 88}, {kFeedback, 100},
             {kDrive, 50}, {kLfoRate, 0.3f}, {kLfoShape, Lfo::Drift}, {kLfoCut, 30}, {kAttack, 400},
             {kRelease, 2000}});
    program("FX Wind", {{kOutput, 8}, {kLevel1, 0}, {kNoise, 100}, {kNoiseColor, kPink}, {kCutoff, 700},
             {kResonance, 70}, {kLfoRate, 0.15f}, {kLfoShape, Lfo::Drift}, {kLfoCut, 50}, {kAttack, 1500},
             {kRelease, 3000}});
    program("FX Bell Shard", {{kOutput, 1.5f}, {kWave1, kSine}, {kOct1, k4}, {kWave3, kSine}, {kOct3, k2},
             {kSemi3, 3}, {kFine3, 14}, {kFm31, 100}, {kCutoff, 6000}, {kResonance, 10}, {kDecay, 1500},
             {kSustain, 0}, {kRelease, 1500}});
    program("FX Space Drip", {{kOutput, 3}, {kWave1, kSine}, {kOct1, k4}, {kGlide, 280}, {kFilter, kSvf},
             {kCutoff, 1600}, {kResonance, 70}, {kEnvAmt, 40}, {kFDecay, 150}, {kDecay, 400}, {kSustain, 0},
             {kRelease, 600}});
    program("FX Geiger", {{kOutput, 5.5f}, {kLevel1, 0}, {kNoise, 60}, {kCutoff, 1500}, {kResonance, 80},
             {kLfoSync, 1}, {kLfoDiv, kD16T}, {kLfoShape, Lfo::SampleHold}, {kLfoCut, 70}, {kDrive, 30}});
    program("FX Alarm", {{kOutput, 1}, {kWave1, kPulse}, {kO3Lo, 1}, {kWave3, kPulse}, {kOct3, k2}, {kO3Key, 0},
             {kO3Pitch, 5}, {kCutoff, 3500}, {kResonance, 20}});
    program("FX Ufo", {{kOutput, 1.5f}, {kWave1, kSine}, {kOct1, k4}, {kO3Lo, 1}, {kWave3, kSine}, {kOct3, k4},
             {kO3Pitch, 3}, {kWobble, 40}, {kWobRate, 3}, {kCutoff, 3000}, {kResonance, 30}, {kDrift, 50}});
    program("FX Broken Radio", {{kOutput, 2.5f}, {kWave1, 45}, {kNoise, 25}, {kWave3, kSaw}, {kOct3, k32},
             {kFm31, 35}, {kCutoff, 1800}, {kResonance, 55}, {kWobble, 90}, {kWobRate, 5.5f}, {kDrift, 100},
             {kLfoRate, 7}, {kLfoShape, Lfo::SampleHold}, {kLfoCut, 35}});
}
