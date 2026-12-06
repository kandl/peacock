// glass_programs.h - Glass's factory bank: Init, then 127 programs in ten blocks of a kind
// (MALLET, BELL, BOWL, BOWED, GLASS, WOOD, METAL, BREATH, PAD, FX).
//
// SPDX-License-Identifier: MIT
//
// Each program is the Init patch with the parameters it names changed (keyed overrides), so a
// parameter added later keeps its default in every program. Output levels the bank: a program's
// loudest 100 ms (K-weighted, a four-note chord) sits near -16.5 dB for struck and plucked
// programs and -18.5 dB for bowed and blown ones, which hold. Every program but Init names its
// Output: the set trim in Glass.cpp is +9.5 dB, so Init at Output 0 sits on the set's Init, and
// the bank's values are 5.5 dB under the ones it was levelled with at +4 dB.

#ifndef GLASS_PROGRAMS_H
#define GLASS_PROGRAMS_H

void Glass::addPrograms()
{
    program("Init", {});

    // ------------------------------------------------------------ MALLET
    program("MALLET Felt Marimba", {{kOut, -1.5f}, {kHard, 28}, {kNoise, 4}, {kMatl, 20}, {kInharm, 30}, {kPos, 24},
                     {kDecay, 1300}, {kDamping, 60}, {kDamper, 45}, {kTube, 18}});
    program("MALLET Glass Vibes", {{kOut, -2}, {kHard, 45}, {kMatl, 70}, {kInharm, 25}, {kPos, 22}, {kDecay, 4500},
                     {kDamping, 55}, {kDamper, 70}, {kBeat, 30}, {kWidth, 65}});
    program("MALLET Kalimba Drift", {{kOut, -6}, {kExc, "Pluck"}, {kPress, 30}, {kMatl, 86}, {kInharm, 58},
                     {kPos, 18}, {kDecay, 1000}, {kDamping, 55}, {kDrift, 14}});
    program("MALLET Hollow Log", {{kOut, -3.5f}, {kHard, 25}, {kNoise, 8}, {kMatl, 16}, {kInharm, 40}, {kDecay, 750},
                     {kDamping, 55}, {kTube, 45}});
    program("MALLET Steel Pan Ghost", {{kOut, -2}, {kHard, 48}, {kMatl, 80}, {kInharm, 12}, {kPos, 34},
                     {kDecay, 1500}, {kDamping, 62}, {kBeat, 18}, {kWidth, 60}});
    program("MALLET Toy Piano", {{kOut, -8.5f}, {kHard, 70}, {kNoise, 12}, {kMatl, 75}, {kInharm, 42}, {kPos, 16},
                     {kDecay, 1300}, {kDamping, 58}, {kDamper, 55}});
    program("MALLET Soft Celesta", {{kOut, -3.5f}, {kHard, 34}, {kInharm, 20}, {kDecay, 1900}, {kDamping, 66},
                     {kWidth, 60}, {kVel, 70}});
    program("MALLET Bouncing Stone", {{kOut, -5.5f}, {kHard, 62}, {kPress, 0}, {kNoise, 12}, {kMatl, 45}, {kInharm, 55},
                     {kDecay, 600}, {kWidth, 60}});
    program("MALLET Dead Stroke", {{kOut, -3}, {kHard, 45}, {kPress, 80}, {kNoise, 8}, {kMatl, 24}, {kInharm, 40},
                     {kDecay, 2200}, {kDamping, 55}});
    program("MALLET Gamelan Bonang", {{kOut, -6}, {kMatl, 88}, {kInharm, 45}, {kPos, 26}, {kDecay, 3800},
                     {kDamping, 42}, {kBeat, 48}, {kWidth, 70}});
    program("MALLET Tongue Drum", {{kOut, 0}, {kHard, 18}, {kMatl, 78}, {kInharm, 15}, {kPos, 40}, {kDecay, 2600},
                     {kDamping, 56}, {kWidth, 55}, {kTube, 20}});
    program("MALLET Bright Xylo", {{kOut, -7}, {kHard, 64}, {kNoise, 8}, {kMatl, 22}, {kInharm, 35}, {kPos, 22},
                     {kDecay, 1000}, {kDamping, 62}});
    program("MALLET Warped Music Box", {{kOut, -2}, {kExc, "Pluck"}, {kHard, 72}, {kPress, 20}, {kMatl, 72},
                     {kInharm, 55}, {kDecay, 2300}, {kDrift, 24}, {kBeat, 18}, {kWidth, 70}, {kLrate, 0.3f},
                     {kLshape, "Drift"}, {kLpitch, 0.08f}});

    // ------------------------------------------------------------ BELL
    program("BELL Church Fog", {{kOut, -6}, {kHard, 60}, {kMatl, 100}, {kDecay, 9000}, {kDamping, 40},
                     {kDamper, 20}, {kBeat, 34}, {kWidth, 70}, {kCut, 9000}});
    program("BELL Hand Bell", {{kOut, -10}, {kHard, 72}, {kMatl, 100}, {kPos, 20}, {kDecay, 3600}, {kWidth, 55}});
    program("BELL Tubular", {{kOut, -9}, {kHard, 76}, {kNoise, 12}, {kPos, 8}, {kDecay, 7000}, {kDamping, 45},
                     {kWidth, 55}});
    program("BELL Slow Detune", {{kOut, -6}, {kHard, 45}, {kMatl, 100}, {kDecay, 12000}, {kDamping, 42},
                     {kDamper, 15}, {kDrift, 45}, {kBeat, 50}, {kSag, -0.4f}, {kWidth, 80}});
    program("BELL Glass Chime", {{kOut, -6}, {kHard, 80}, {kMatl, 62}, {kInharm, 65}, {kPos, 12}, {kDecay, 5000},
                     {kBeat, 25}, {kWidth, 80}});
    program("BELL Wind Chimes", {{kOut, -9.5f}, {kHard, 76}, {kPress, 12}, {kMatl, 85}, {kInharm, 55}, {kDecay, 4200},
                     {kDamping, 45}, {kDrift, 20}, {kWidth, 100}});
    program("BELL Cracked Bell", {{kOut, -6}, {kHard, 65}, {kNoise, 24}, {kMatl, 92}, {kInharm, 85},
                     {kDecay, 5000}, {kDamping, 46}, {kBeat, 70}});
    program("BELL Tiny Cymbal", {{kOut, -11.5f}, {kHard, 80}, {kNoise, 25}, {kMatl, 90}, {kInharm, 70}, {kPos, 8},
                     {kDecay, 3000}, {kDamping, 32}, {kWidth, 75}});
    program("BELL Underwater", {{kOut, -7}, {kHard, 40}, {kMatl, 98}, {kDecay, 8000}, {kDamping, 44}, {kTube, 20},
                     {kCut, 1200}, {kRes, 30}, {kLrate, 0.4f}, {kLshape, "Drift"}, {kLpitch, 0.15f}});
    program("BELL Agogo", {{kOut, -6.5f}, {kHard, 65}, {kPress, 54}, {kMatl, 82}, {kInharm, 35}, {kPos, 22},
                     {kDecay, 1300}, {kDamping, 55}});
    program("BELL Distant Carillon", {{kOut, -6.5f}, {kMatl, 100}, {kDecay, 14000}, {kDamping, 40}, {kDrift, 14},
                     {kBeat, 24}, {kWidth, 60}, {kCut, 4000}, {kAtk, 8}});
    program("BELL Gong Swell", {{kOut, -3.5f}, {kHard, 24}, {kMatl, 92}, {kInharm, 60}, {kDecay, 20000}, {kDamping, 30},
                     {kBeat, 30}, {kSag, 1.2f}, {kWidth, 80}});
    program("BELL Prayer Bell", {{kOut, -5.5f}, {kHard, 34}, {kMatl, 100}, {kDecay, 10000}, {kDamping, 45}, {kDamper, 15},
                     {kBeat, 40}, {kWidth, 70}});

    // ------------------------------------------------------------ BOWL
    program("BOWL Singing Bowl", {{kOut, -4}, {kExc, "Bow"}, {kPress, 45}, {kInharm, 55}, {kDecay, 10000},
                     {kDamping, 40}, {kBeat, 45}, {kWidth, 60}, {kAtk, 300}});
    program("BOWL Struck Bowl", {{kOut, -0.5f}, {kHard, 25}, {kMatl, 62}, {kDecay, 12000}, {kDamping, 35}, {kDamper, 15},
                     {kBeat, 50}, {kWidth, 60}});
    program("BOWL Crystal Bowl", {{kOut, -3.5f}, {kExc, "Bow"}, {kPress, 35}, {kInharm, 20}, {kDecay, 15000},
                     {kDamping, 70}, {kBeat, 30}, {kWidth, 65}, {kAtk, 800}});
    program("BOWL Tibetan Rim", {{kOut, 0.5f}, {kExc, "Bow"}, {kPress, 60}, {kNoise, 20}, {kMatl, 85}, {kDecay, 8000},
                     {kBeat, 55}, {kWidth, 70}});
    program("BOWL Water Bowl", {{kOut, -1.5f}, {kHard, 34}, {kMatl, 65}, {kDecay, 9000}, {kDamping, 40}, {kBeat, 40},
                     {kWidth, 65}, {kLrate, 0.4f}, {kLpitch, 0.25f}});
    program("BOWL Bowl Swarm", {{kOut, -2.5f}, {kExc, "Bow"}, {kPress, 40}, {kMatl, 64}, {kDecay, 9000}, {kDrift, 40},
                     {kBeat, 80}, {kWidth, 100}, {kAtk, 500}});
    program("BOWL Rim Ring", {{kOut, -3}, {kExc, "Bow"}, {kPress, 25}, {kNoise, 5}, {kMatl, 58}, {kInharm, 40},
                     {kDecay, 20000}, {kDamping, 55}, {kBeat, 35}, {kAtk, 1500}});
    program("BOWL Copper Basin", {{kOut, -3}, {kHard, 45}, {kMatl, 80}, {kInharm, 45}, {kDecay, 7000},
                     {kDamping, 45}, {kBeat, 35}, {kTube, 15}});
    program("BOWL Small Bowl Bounce", {{kOut, -5}, {kPress, 15}, {kMatl, 66}, {kDecay, 6000}, {kDamping, 45},
                     {kBeat, 35}, {kWidth, 60}});
    program("BOWL Breath Bowl", {{kOut, 0}, {kExc, "Blow"}, {kHard, 50}, {kPress, 45}, {kNoise, 12}, {kMatl, 62},
                     {kDecay, 6000}, {kBeat, 45}});
    program("BOWL Low Gong Bowl", {{kOut, 5.5f}, {kExc, "Bow"}, {kPress, 55}, {kMatl, 90}, {kDecay, 15000},
                     {kDamping, 40}, {kBeat, 50}, {kWidth, 70}, {kTrans, -12}});
    program("BOWL Healing Fifths", {{kOut, -0.5f}, {kExc, "Bow"}, {kPress, 42}, {kMatl, 100}, {kInharm, 30},
                     {kDecay, 12000}, {kBeat, 35}, {kWidth, 70}, {kAtk, 1000}});

    // ------------------------------------------------------------ BOWED
    program("BOWED Glass Rod", {{kOut, -5}, {kExc, "Bow"}, {kDecay, 6000}, {kAtk, 150}});
    program("BOWED Metal Plate", {{kOut, 1}, {kExc, "Bow"}, {kPress, 65}, {kNoise, 25}, {kMatl, 82}, {kInharm, 55},
                     {kDecay, 9000}, {kBeat, 20}, {kWidth, 80}});
    program("BOWED Musical Saw", {{kOut, 4}, {kExc, "Bow"}, {kPress, 40}, {kNoise, 6}, {kMatl, 70}, {kInharm, 30},
                     {kDecay, 5000}, {kDamping, 65}, {kAtk, 200}, {kLrate, 5}, {kLpitch, 0.25f}, {kVmode, "Legato"},
                     {kGlide, 120}});
    program("BOWED Cello Ghost", {{kOut, -7.5f}, {kExc, "Bow"}, {kPress, 60}, {kNoise, 30}, {kMatl, 80}, {kInharm, 0},
                     {kDecay, 3000}, {kDamper, 70}, {kWidth, 40}, {kTube, 25}, {kAtk, 80}, {kLrate, 5},
                     {kLpitch, 0.1f}, {kTrans, -12}});
    program("BOWED Wood Fiddle", {{kOut, -10.5f}, {kExc, "Bow"}, {kPress, 55}, {kNoise, 30}, {kMatl, 20}, {kInharm, 10},
                     {kDamper, 60}, {kTube, 30}});
    program("BOWED Cymbal Scrape", {{kOut, -1}, {kExc, "Bow"}, {kPress, 85}, {kNoise, 60}, {kMatl, 80},
                     {kInharm, 40}, {kDecay, 10000}, {kDamping, 25}, {kWidth, 100}});
    program("BOWED Stone Moan", {{kOut, -3.5f}, {kExc, "Bow"}, {kPress, 70}, {kNoise, 25}, {kMatl, 40}, {kDecay, 5000},
                     {kCut, 3000}, {kTrans, -12}});
    program("BOWED Vibraphone Bow", {{kOut, 0}, {kExc, "Bow"}, {kPress, 45}, {kMatl, 70}, {kInharm, 25},
                     {kDecay, 8000}, {kBeat, 25}, {kWidth, 60}, {kAtk, 300}});
    program("BOWED Ice Shelf", {{kOut, -4.5f}, {kExc, "Bow"}, {kPress, 60}, {kNoise, 15}, {kInharm, 75}, {kDecay, 12000},
                     {kDrift, 25}, {kBeat, 30}, {kWidth, 90}});
    program("BOWED Erhu Glide", {{kOut, -0.5f}, {kExc, "Bow"}, {kNoise, 35}, {kMatl, 80}, {kInharm, 0}, {kDecay, 3000},
                     {kDamper, 65}, {kTube, 40}, {kLrate, 5.5f}, {kLpitch, 0.15f}, {kVmode, "Legato"},
                     {kGlide, 180}});
    program("BOWED Rusty Hinge", {{kOut, 5}, {kExc, "Bow"}, {kPress, 90}, {kNoise, 70}, {kMatl, 85},
                     {kInharm, 70}, {kDecay, 4000}, {kSag, 1.5f}, {kWidth, 70}});
    program("BOWED Bell Drone", {{kOut, -0.5f}, {kExc, "Bow"}, {kPress, 40}, {kMatl, 100}, {kDecay, 15000}, {kDrift, 15},
                     {kBeat, 30}, {kWidth, 80}, {kAtk, 1200}});
    program("BOWED Wire Fence", {{kOut, -1.5f}, {kExc, "Bow"}, {kPress, 75}, {kNoise, 40}, {kMatl, 82}, {kInharm, 30},
                     {kDecay, 7000}, {kBeat, 40}, {kWidth, 100}});

    // ------------------------------------------------------------ GLASS
    program("GLASS Wine Glass", {{kOut, -2}, {kExc, "Bow"}, {kPress, 35}, {kNoise, 5}, {kMatl, 62}, {kInharm, 40},
                     {kDecay, 12000}, {kBeat, 20}, {kWidth, 60}, {kAtk, 600}});
    program("GLASS Glass Harmonica", {{kOut, -4.5f}, {kExc, "Bow"}, {kPress, 30}, {kInharm, 15}, {kDecay, 6000},
                     {kDamping, 70}, {kWidth, 60}, {kAtk, 300}, {kLrate, 0.5f}, {kLshape, "Drift"},
                     {kLpitch, 0.05f}});
    program("GLASS Shard Mallet", {{kOut, -10}, {kHard, 78}, {kNoise, 20}, {kMatl, 64}, {kInharm, 80}, {kPos, 12},
                     {kDecay, 1800}, {kWidth, 70}});
    program("GLASS Bottle Blow", {{kOut, -13}, {kExc, "Blow"}, {kHard, 35}, {kPress, 45}, {kNoise, 30}, {kMatl, 55},
                     {kDecay, 2000}, {kTube, 70}});
    program("GLASS Glass Marimba", {{kOut, -5}, {kHard, 50}, {kInharm, 25}, {kPos, 22}, {kDamping, 60}});
    program("GLASS Frozen Lake", {{kOut, -8}, {kHard, 70}, {kMatl, 63}, {kInharm, 70}, {kDecay, 3000},
                     {kDamping, 30}, {kSag, 2.5f}, {kWidth, 70}});
    program("GLASS Prism Keys", {{kOut, -3}, {kHard, 60}, {kInharm, 45}, {kDecay, 3000}, {kBeat, 30}, {kWidth, 80},
                     {kLrate, 0.2f}, {kLpos, 30}});
    program("GLASS Window Tap", {{kOut, -6}, {kHard, 70}, {kPress, 70}, {kNoise, 15}, {kMatl, 58}, {kDecay, 1300},
                     {kDamping, 60}});
    program("GLASS Thin Ice", {{kOut, -5}, {kExc, "Pluck"}, {kHard, 80}, {kPress, 70}, {kMatl, 66}, {kInharm, 85},
                     {kDecay, 1800}, {kWidth, 70}});
    program("GLASS Chandelier", {{kOut, -9}, {kHard, 86}, {kPress, 8}, {kMatl, 65}, {kInharm, 70}, {kDecay, 4000},
                     {kDrift, 15}, {kWidth, 100}});
    program("GLASS Lens Flare", {{kOut, -3}, {kExc, "Bow"}, {kPress, 45}, {kDecay, 8000}, {kWidth, 90}, {kAtk, 400},
                     {kLrate, 0.15f}, {kLshape, "Triangle"}, {kLpos, 50}, {kLmatl, 15}});
    program("GLASS Crystal Pluck", {{kOut, -4.5f}, {kExc, "Pluck"}, {kHard, 70}, {kInharm, 30}, {kTube, 25}});
    program("GLASS Breath Glass", {{kOut, -1.5f}, {kExc, "Blow"}, {kPress, 55}, {kNoise, 35}, {kMatl, 64}, {kDecay, 5000},
                     {kBeat, 25}});

    // ------------------------------------------------------------ WOOD
    program("WOOD Wood Block", {{kOut, -5.5f}, {kPress, 54}, {kMatl, 18}, {kPos, 28}, {kDecay, 520}});
    program("WOOD Log Drum", {{kOut, -6}, {kHard, 35}, {kMatl, 22}, {kDecay, 900}, {kTube, 60}});
    program("WOOD Balafon", {{kOut, -1}, {kNoise, 40}, {kMatl, 22}, {kDecay, 800}, {kBeat, 40}, {kTube, 40}});
    program("WOOD Box Pluck", {{kOut, -6.5f}, {kExc, "Pluck"}, {kHard, 50}, {kMatl, 20}, {kDecay, 1200}, {kTube, 50}});
    program("WOOD Temple Blocks", {{kOut, -2.5f}, {kHard, 60}, {kMatl, 30}, {kInharm, 40}, {kPos, 28}, {kDecay, 600},
                     {kTube, 35}, {kTubeTune, 7}});
    program("WOOD Hollow Bamboo", {{kOut, -5.5f}, {kHard, 40}, {kNoise, 25}, {kMatl, 15}, {kInharm, 25}, {kDecay, 700},
                     {kTube, 60}});
    program("WOOD Seed Rattle", {{kOut, -2.5f}, {kHard, 65}, {kPress, 2}, {kNoise, 35}, {kMatl, 20}, {kDecay, 450},
                     {kWidth, 80}, {kCut, 600}, {kFtype, "HP"}});
    program("WOOD Wooden Flute", {{kOut, -15}, {kExc, "Blow"}, {kHard, 45}, {kNoise, 40}, {kMatl, 20},
                     {kTube, 85}});
    program("WOOD Bowed Branch", {{kOut, -5}, {kExc, "Bow"}, {kPress, 70}, {kNoise, 35}, {kMatl, 25}, {kInharm, 60},
                     {kDecay, 1800}});
    program("WOOD Driftwood", {{kOut, 0}, {kHard, 40}, {kMatl, 20}, {kInharm, 70}, {kDecay, 1500}, {kDrift, 35},
                     {kBeat, 20}, {kWidth, 70}});
    program("WOOD Slit Drum", {{kOut, -5}, {kHard, 30}, {kMatl, 18}, {kInharm, 45}, {kDecay, 1500}, {kTube, 50}});
    program("WOOD Clave Dust", {{kOut, -6}, {kHard, 58}, {kPress, 56}, {kNoise, 15}, {kMatl, 25}, {kPos, 25},
                     {kDecay, 650}});
    program("WOOD Soft Mallet Bass", {{kOut, -4.5f}, {kHard, 15}, {kMatl, 20}, {kDecay, 1500}, {kTube, 40}, {kCut, 3000},
                     {kTrans, -12}});

    // ------------------------------------------------------------ METAL
    program("METAL Spring Plate", {{kOut, -6}, {kHard, 70}, {kNoise, 30}, {kMatl, 80}, {kInharm, 80},
                     {kDecay, 4000}, {kBeat, 40}, {kWidth, 90}});
    program("METAL Anvil", {{kOut, -9}, {kHard, 82}, {kPress, 58}, {kNoise, 15}, {kMatl, 85}, {kPos, 14}});
    program("METAL Low Steel Drum", {{kOut, -5}, {kHard, 40}, {kMatl, 80}, {kInharm, 10}, {kDecay, 1200},
                     {kTrans, -12}});
    program("METAL Rail Strike", {{kOut, -9}, {kHard, 85}, {kMatl, 78}, {kInharm, 60}, {kDecay, 6000},
                     {kSag, 0.4f}, {kWidth, 70}});
    program("METAL Brake Drum", {{kOut, -6}, {kHard, 90}, {kPress, 60}, {kNoise, 30}, {kMatl, 88}, {kInharm, 55},
                     {kDecay, 1600}});
    program("METAL Pipe Clang", {{kOut, -5.5f}, {kHard, 80}, {kPos, 5}, {kDecay, 3500}, {kTube, 35}});
    program("METAL Tin Can", {{kOut, -2}, {kHard, 75}, {kPress, 70}, {kMatl, 75}, {kInharm, 75}, {kDecay, 500},
                     {kTube, 30}, {kTubeTune, 5}});
    program("METAL Bent Tine", {{kOut, -6}, {kExc, "Pluck"}, {kHard, 60}, {kPress, 90}, {kMatl, 82}, {kInharm, 65},
                     {kDecay, 2000}, {kSag, -0.5f}});
    program("METAL Gong Roll", {{kOut, -9}, {kHard, 30}, {kPress, 0}, {kMatl, 92}, {kDecay, 12000}, {kBeat, 40},
                     {kWidth, 80}});
    program("METAL Thunder Sheet", {{kOut, -10.5f}, {kHard, 40}, {kPress, 10}, {kNoise, 50}, {kMatl, 95}, {kInharm, 90},
                     {kDecay, 8000}, {kWidth, 100}, {kTrans, -24}});
    program("METAL Cymbal Swell", {{kOut, -0.5f}, {kHard, 80}, {kNoise, 40}, {kMatl, 95}, {kInharm, 85}, {kDecay, 15000},
                     {kDamping, 25}, {kCut, 400}, {kFtype, "HP"}, {kAtk, 1200}});
    program("METAL Robot Chime", {{kOut, -5.5f}, {kHard, 75}, {kMatl, 80}, {kInharm, 30}, {kDecay, 800}, {kLsync, "On"},
                     {kLdiv, "1/16"}, {kLshape, "S&H"}, {kLpos, 40}, {kLpitch, 0.5f}});
    program("METAL Wire Pluck", {{kOut, -3}, {kExc, "Pluck"}, {kHard, 70}, {kPress, 40}, {kMatl, 80}, {kInharm, 0},
                     {kPos, 12}, {kDecay, 3000}});

    // ------------------------------------------------------------ BREATH
    program("BREATH Bottle Choir", {{kOut, -12.5f}, {kExc, "Blow"}, {kHard, 30}, {kPress, 45}, {kNoise, 25}, {kMatl, 58},
                     {kBeat, 20}, {kWidth, 80}, {kTube, 80}});
    program("BREATH Shakuhachi", {{kOut, -8.5f}, {kExc, "Blow"}, {kHard, 50}, {kPress, 55}, {kNoise, 55}, {kMatl, 20},
                     {kTube, 90}, {kLrate, 4.5f}, {kLpitch, 0.1f}, {kVmode, "Legato"}, {kGlide, 60}});
    program("BREATH Ocarina", {{kOut, -12.5f}, {kExc, "Blow"}, {kHard, 25}, {kPress, 40}, {kNoise, 15}, {kMatl, 20},
                     {kInharm, 0}, {kTube, 70}});
    program("BREATH Wind in Pipes", {{kOut, -9}, {kExc, "Blow"}, {kHard, 70}, {kPress, 70}, {kNoise, 70},
                     {kMatl, 82}, {kInharm, 40}, {kDrift, 30}, {kWidth, 100}});
    program("BREATH Overblown Flute", {{kOut, -18}, {kExc, "Blow"}, {kHard, 65}, {kPress, 90}, {kNoise, 40},
                     {kTube, 85}});
    program("BREATH Glass Whistle", {{kOut, -3.5f}, {kExc, "Blow"}, {kHard, 75}, {kPress, 30}, {kNoise, 15}, {kPos, 50}});
    program("BREATH Breathing Bell", {{kOut, -1.5f}, {kExc, "Blow"}, {kHard, 50}, {kMatl, 100}, {kDecay, 8000},
                     {kBeat, 35}});
    program("BREATH Pan Pipes", {{kOut, -16}, {kExc, "Blow"}, {kHard, 40}, {kNoise, 45}, {kMatl, 20}, {kInharm, 0},
                     {kTube, 100}, {kAtk, 40}});
    program("BREATH Hollow Wind", {{kOut, -0.5f}, {kExc, "Blow"}, {kHard, 20}, {kPress, 35}, {kNoise, 60}, {kMatl, 40},
                     {kWidth, 100}, {kCut, 2500}, {kLrate, 0.2f}, {kLshape, "Drift"}, {kLpos, 40}});
    program("BREATH Tube Drone", {{kOut, -7.5f}, {kExc, "Blow"}, {kHard, 35}, {kPress, 80}, {kNoise, 30}, {kMatl, 0},
                     {kTube, 85}, {kTubeTune, -12}, {kVmode, "Mono"}, {kTrans, -12}});
    program("BREATH Steam Valve", {{kOut, -17}, {kExc, "Blow"}, {kHard, 95}, {kPress, 95}, {kNoise, 90},
                     {kMatl, 85}, {kCut, 800}, {kFtype, "HP"}});
    program("BREATH Whispering Plate", {{kOut, 2}, {kExc, "Blow"}, {kHard, 60}, {kPress, 30}, {kNoise, 40},
                     {kMatl, 80}, {kInharm, 70}, {kDecay, 10000}, {kBeat, 30}});

    // ------------------------------------------------------------ PAD
    program("PAD Glass Cathedral", {{kOut, -3}, {kExc, "Bow"}, {kPress, 40}, {kMatl, 62}, {kDecay, 15000},
                     {kDamper, 50}, {kDrift, 25}, {kBeat, 35}, {kWidth, 100}, {kAtk, 1500}, {kLrate, 0.1f},
                     {kLshape, "Drift"}, {kLmatl, 15}});
    program("PAD Frozen Choir", {{kOut, -4.5f}, {kExc, "Blow"}, {kHard, 40}, {kPress, 45}, {kMatl, 100}, {kDrift, 20},
                     {kBeat, 40}, {kTube, 30}, {kAtk, 1200}});
    program("PAD Aurora Plate", {{kOut, 6}, {kExc, "Bow"}, {kPress, 40}, {kMatl, 82}, {kInharm, 55}, {kBeat, 50},
                     {kWidth, 100}, {kAtk, 2000}, {kLrate, 0.08f}, {kLpos, 40}});
    program("PAD Slow Bloom", {{kOut, 2}, {kHard, 40}, {kDecay, 20000}, {kDamping, 35}, {kDrift, 20}, {kBeat, 30},
                     {kWidth, 80}, {kAtk, 1800}});
    program("PAD Tide Bowls", {{kOut, 1.5f}, {kExc, "Bow"}, {kPress, 35}, {kMatl, 66}, {kDecay, 20000}, {kBeat, 60},
                     {kAtk, 1800}, {kLrate, 0.05f}, {kLshape, "Triangle"}, {kLmatl, 25}});
    program("PAD Drifting Organ", {{kOut, -11}, {kExc, "Blow"}, {kPress, 45}, {kMatl, 80}, {kInharm, 0},
                     {kDrift, 30}, {kTube, 70}, {kAtk, 400}});
    program("PAD Breathing Glass", {{kOut, 1}, {kExc, "Blow"}, {kPress, 40}, {kDrift, 30}, {kBeat, 45},
                     {kLrate, 0.15f}, {kLshape, "Drift"}, {kLpos, 30}});
    program("PAD Warm Wood Drone", {{kOut, -10.5f}, {kExc, "Bow"}, {kPress, 45}, {kMatl, 20}, {kDrift, 25}, {kTube, 35},
                     {kCut, 3500}, {kAtk, 1500}, {kTrans, -12}});
    program("PAD Bell Haze", {{kOut, -3.5f}, {kHard, 50}, {kMatl, 100}, {kDecay, 18000}, {kDrift, 35}, {kBeat, 40},
                     {kWidth, 100}, {kCut, 6000}, {kAtk, 1200}});
    program("PAD Northern Ice", {{kOut, -2.5f}, {kExc, "Bow"}, {kMatl, 63}, {kInharm, 70}, {kDrift, 30}, {kBeat, 30},
                     {kSag, -0.3f}, {kAtk, 2500}});
    program("PAD Stone Circle", {{kOut, -5}, {kExc, "Bow"}, {kPress, 45}, {kMatl, 40}, {kInharm, 35}, {kBeat, 25},
                     {kTube, 30}, {kCut, 2500}, {kRes, 20}, {kAtk, 2000}});
    program("PAD Shimmer Field", {{kOut, 6.5f}, {kExc, "Bow"}, {kPress, 40}, {kMatl, 80}, {kInharm, 20}, {kPos, 50},
                     {kBeat, 60}, {kWidth, 100}, {kLrate, 0.11f}, {kLpos, 60}});
    program("PAD Sunken Organ", {{kOut, -15}, {kExc, "Blow"}, {kPress, 40}, {kMatl, 100}, {kDrift, 30}, {kTube, 80},
                     {kTubeTune, -12}, {kCut, 1500}, {kRes, 25}});

    // ------------------------------------------------------------ FX
    program("FX Glitch Shards", {{kOut, -6}, {kHard, 95}, {kPress, 0}, {kMatl, 64}, {kInharm, 90}, {kDecay, 800},
                     {kWidth, 100}, {kLsync, "On"}, {kLdiv, "1/16"}, {kLshape, "S&H"}, {kLpitch, 3}});
    program("FX Laser Ice", {{kOut, -7.5f}, {kHard, 80}, {kSag, 12}});
    program("FX Rising Metal", {{kOut, -8.5f}, {kHard, 70}, {kMatl, 80}, {kDecay, 4000}, {kSag, -12}, {kWidth, 70}});
    program("FX Broken Radio", {{kOut, 6}, {kExc, "Blow"}, {kPress, 60}, {kNoise, 80}, {kMatl, 85}, {kInharm, 85},
                     {kCut, 1500}, {kRes, 60}, {kFtype, "BP"}, {kLsync, "On"}, {kLdiv, "1/8"}, {kLshape, "S&H"},
                     {kLmatl, 50}});
    program("FX Wobble Bowl", {{kOut, -3.5f}, {kExc, "Bow"}, {kMatl, 62}, {kDecay, 8000}, {kBeat, 40}, {kLsync, "On"},
                     {kLdiv, "1/16"}, {kLshape, "Triangle"}, {kLpitch, 0.8f}});
    program("FX Morphing Object", {{kOut, -8}, {kHard, 60}, {kMatl, 50}, {kDecay, 6000}, {kLsync, "On"},
                     {kLdiv, "1/1"}, {kLshape, "Saw"}, {kLmatl, 100}});
    program("FX Sonar Ping", {{kOut, -6}, {kHard, 30}, {kInharm, 0}, {kPos, 50}, {kDecay, 9000}, {kDamping, 100},
                     {kSag, 0.2f}, {kWidth, 0}});
    program("FX Drunk Clock", {{kOut, -6.5f}, {kHard, 65}, {kMatl, 25}, {kDecay, 500}, {kDrift, 60}, {kLshape, "S&H"},
                     {kLpitch, 2}});
    program("FX Metal Rain", {{kOut, -8.5f}, {kHard, 90}, {kPress, 0}, {kNoise, 40}, {kMatl, 88}, {kInharm, 75},
                     {kDecay, 1500}, {kDrift, 40}, {kWidth, 100}, {kLsync, "On"}, {kLdiv, "1/16"}, {kLshape, "S&H"},
                     {kLpos, 50}});
    program("FX Alien Throat", {{kOut, -6}, {kExc, "Blow"}, {kHard, 40}, {kPress, 80}, {kNoise, 50}, {kMatl, 0},
                     {kTube, 60}, {kTubeTune, 7}, {kLrate, 0.5f}, {kLshape, "Drift"}, {kLmatl, 40}});
    program("FX Spectral Smear", {{kOut, 0}, {kExc, "Bow"}, {kPress, 70}, {kMatl, 100}, {kInharm, 100},
                     {kDrift, 80}, {kBeat, 90}, {kWidth, 100}, {kLmatl, 30}});
    program("FX Collapse", {{kOut, -9}, {kHard, 85}, {kPress, 5}, {kNoise, 60}, {kMatl, 95}, {kInharm, 100},
                     {kDecay, 10000}, {kDrift, 70}, {kBeat, 80}, {kSag, -7}});
}

#endif // GLASS_PROGRAMS_H
