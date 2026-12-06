// felt_programs.h - Felt's factory bank: Init, then 127 programs in ten blocks of a kind
// (FELT, KEYS, TINE, REED, TOY, WORN, DREAM, PAD, LOFI, FX).
//
// SPDX-License-Identifier: MIT
//
// Each program is the Init patch with the parameters it names changed (keyed overrides), so a
// parameter added later keeps its default in every program. Output levels the bank: a program's
// loudest 100 ms (K-weighted, a four-note chord at velocity 100) sits within a decibel or two of
// Init's, which tests/check.py's programs_loudness measures.

#ifndef FELT_PROGRAMS_H
#define FELT_PROGRAMS_H

void Felt::addPrograms()
{
    program("Init", {});

    // ------------------------------------------------------------ FELT
    // The felt piano: hammers with cloth between them and the strings, the room close by.
    program("FELT Upright", {{kOut, -4}, {kHard, 38}, {kUnison, 7}, {kBody, 58}, {kMech, 45}, {kDecay, 8000},
                     {kDamper, 72}, {kTone, -8}, {kWidth, 45}});
    program("FELT Soft Hammers", {{kOut, -3.5f}, {kHard, 22}, {kUnison, 9}, {kBody, 52}, {kMech, 38}, {kDecay, 9000},
                     {kDamper, 68}, {kTone, -18}, {kVel, 70}, {kWidth, 50}});
    program("FELT Muted Strings", {{kOut, 2}, {kHard, 30}, {kUnison, 5}, {kBody, 40}, {kMech, 55}, {kDecay, 2600},
                     {kDamper, 88}, {kTone, -22}, {kWidth, 38}});
    program("FELT Close Mic", {{kOut, 4}, {kHard, 44}, {kUnison, 6}, {kBody, 34}, {kMech, 62}, {kDecay, 7000},
                     {kDamper, 70}, {kTone, 6}, {kWidth, 28}});
    program("FELT Pianissimo", {{kOut, -4.5f}, {kHard, 16}, {kUnison, 8}, {kBody, 55}, {kMech, 30}, {kDecay, 11000},
                     {kDamper, 60}, {kTone, -26}, {kVel, 84}, {kWidth, 55}});
    program("FELT Blanket", {{kOut, -8}, {kHard, 12}, {kUnison, 10}, {kBody, 62}, {kMech, 42}, {kDecay, 6000},
                     {kDamper, 80}, {kTone, -40}, {kWidth, 48}});
    program("FELT Wool Hammers", {{kOut, -5}, {kHard, 26}, {kUnison, 12}, {kBody, 56}, {kMech, 36}, {kDecay, 9500},
                     {kDamper, 66}, {kStretch, 58}, {kTone, -14}, {kWidth, 52}});
    program("FELT Parlour", {{kOut, -6.5f}, {kHard, 48}, {kUnison, 14}, {kBody, 66}, {kMech, 48}, {kDecay, 7500},
                     {kDamper, 74}, {kStretch, 62}, {kDrift, 6}, {kWidth, 46}});
    program("FELT Night Practice", {{kOut, -1.5f}, {kHard, 20}, {kUnison, 8}, {kBody, 46}, {kMech, 52}, {kDecay, 5500},
                     {kDamper, 84}, {kTone, -20}, {kVel, 76}, {kWidth, 40}});
    program("FELT Attic Upright", {{kOut, -7}, {kHard, 34}, {kUnison, 18}, {kBody, 60}, {kMech, 58}, {kDecay, 6500},
                     {kDamper, 76}, {kStretch, 66}, {kDetune, 14}, {kSeed, 23}, {kWidth, 50}});
    program("FELT Low Bed", {{kOut, -10}, {kHard, 18}, {kUnison, 11}, {kBody, 72}, {kMech, 34}, {kDecay, 14000},
                     {kDamper, 52}, {kTone, -34}, {kAtk, 40}, {kWidth, 60}});
    program("FELT Dust", {{kOut, 0.5f}, {kHard, 28}, {kUnison, 9}, {kBody, 50}, {kMech, 68}, {kDecay, 7000},
                     {kDamper, 72}, {kAge, 22}, {kFlutter, 14}, {kWidth, 44}});
    program("FELT Lullaby Box", {{kOut, 2}, {kHard, 24}, {kUnison, 16}, {kBody, 44}, {kMech, 30}, {kDecay, 4200},
                     {kDamper, 78}, {kStretch, 72}, {kTone, -10}, {kWidth, 56}});
    program("FELT Warm Room", {{kOut, -10.5f}, {kHard, 40}, {kUnison, 7}, {kBody, 78}, {kMech, 40}, {kDecay, 8500},
                     {kDamper, 68}, {kTone, -12}, {kWidth, 62}});
    program("FELT Staccato", {{kOut, 7.5f}, {kHard, 56}, {kUnison, 4}, {kBody, 38}, {kMech, 50}, {kDecay, 1400},
                     {kDamper, 96}, {kTone, 4}, {kVel, 50}, {kWidth, 34}});
    program("FELT Hushed Keys", {{kOut, -1.5f}, {kHard, 14}, {kUnison, 13}, {kBody, 48}, {kMech, 26}, {kDecay, 10000},
                     {kDamper, 64}, {kTone, -30}, {kAtk, 12}, {kVel, 80}, {kWidth, 58}});

    // ------------------------------------------------------------ KEYS
    // Pianos and keyboards with the cloth taken out: harder hammers, plainer rooms.
    program("KEYS Studio Grand", {{kOut, -6}, {kHard, 62}, {kUnison, 5}, {kBody, 62}, {kMech, 30}, {kDecay, 12000},
                     {kDamper, 66}, {kStretch, 44}, {kTone, 10}, {kWidth, 58}});
    program("KEYS Bright Upright", {{kOut, -2}, {kHard, 76}, {kUnison, 8}, {kBody, 54}, {kMech, 38}, {kDecay, 7000},
                     {kDamper, 74}, {kTone, 24}, {kWidth, 46}});
    program("KEYS Honky Tonk", {{kOut, -1.5f}, {kHard, 72}, {kUnison, 34}, {kBody, 58}, {kMech, 44}, {kDecay, 5500},
                     {kDamper, 78}, {kStretch, 70}, {kDetune, 22}, {kSeed, 41}, {kTone, 16}, {kWidth, 50}});
    program("KEYS Saloon", {{kOut, 1.5f}, {kHard, 84}, {kUnison, 42}, {kBody, 50}, {kMech, 52}, {kDecay, 4000},
                     {kDamper, 84}, {kStretch, 78}, {kDetune, 34}, {kSeed, 57}, {kTone, 28}, {kWidth, 42}});
    program("KEYS Celeste", {{kOut, 6.5f}, {kHard, 44}, {kUnison, 3}, {kBody, 30}, {kMech, 18}, {kDecay, 5000},
                     {kDamper, 40}, {kStretch, 34}, {kTone, 18}, {kWidth, 62}});
    program("KEYS Music Box", {{kOut, 6.5f}, {kModel, "Toy"}, {kHard, 58}, {kUnison, 2}, {kBark, 14}, {kBody, 26},
                     {kMech, 22}, {kDecay, 9000}, {kDamper, 30}, {kTone, 20}, {kWidth, 64}});
    program("KEYS Funk Bite", {{kOut, 10}, {kModel, "Reed"}, {kHard, 92}, {kUnison, 2}, {kBark, 62}, {kBody, 36},
                     {kMech, 48}, {kDecay, 1800}, {kDamper, 92}, {kTone, 30}, {kVel, 80}, {kWidth, 30}});
    program("KEYS Harpsichord", {{kOut, 2.5f}, {kModel, "Reed"}, {kHard, 100}, {kUnison, 6}, {kBark, 30}, {kBody, 44},
                     {kMech, 30}, {kDecay, 3000}, {kDamper, 86}, {kStretch, 40}, {kTone, 34}, {kVel, 10},
                     {kWidth, 54}});
    program("KEYS Prepared", {{kOut, 3}, {kHard, 66}, {kUnison, 20}, {kBody, 40}, {kMech, 78}, {kDecay, 1100},
                     {kDamper, 90}, {kStretch, 88}, {kTone, 12}, {kWidth, 48}});
    program("KEYS Pub Piano", {{kOut, -6}, {kHard, 70}, {kUnison, 26}, {kBody, 64}, {kMech, 56}, {kDecay, 6000},
                     {kDamper, 80}, {kStretch, 64}, {kDetune, 16}, {kSeed, 11}, {kAge, 14}, {kWidth, 44}});
    program("KEYS Church Upright", {{kOut, -12.5f}, {kHard, 52}, {kUnison, 10}, {kBody, 84}, {kMech, 34}, {kDecay, 16000},
                     {kDamper, 48}, {kTone, -6}, {kWidth, 70}});
    program("KEYS Glass Keys", {{kOut, 7}, {kModel, "Toy"}, {kHard, 48}, {kUnison, 4}, {kBark, 8}, {kBody, 22},
                     {kMech, 16}, {kDecay, 14000}, {kDamper, 24}, {kStretch, 30}, {kTone, 26}, {kAtk, 8},
                     {kWidth, 68}});
    program("KEYS Steel Strung", {{kOut, 1.5f}, {kHard, 88}, {kUnison, 16}, {kBody, 46}, {kMech, 40}, {kDecay, 9000},
                     {kDamper, 70}, {kStretch, 56}, {kTone, 32}, {kVel, 72}, {kWidth, 52}});

    // ------------------------------------------------------------ TINE
    // The tine piano: a tone bar over a pickup, which barks when the key is hit hard.
    program("TINE Original", {{kOut, -1.5f}, {kModel, "Tine"}, {kHard, 42}, {kUnison, 3}, {kBark, 34}, {kBody, 40},
                     {kMech, 28}, {kDecay, 6000}, {kDamper, 76}, {kTone, 6}, {kWidth, 46}});
    program("TINE Cabinet", {{kOut, -3.5f}, {kModel, "Tine"}, {kHard, 38}, {kUnison, 4}, {kBark, 28}, {kBody, 48},
                     {kMech, 24}, {kDecay, 7000}, {kDamper, 72}, {kTrem, 42}, {kTrate, 5.2f}, {kTpan, 70},
                     {kWidth, 60}});
    program("TINE Stage Bark", {{kOut, 4}, {kModel, "Tine"}, {kHard, 68}, {kUnison, 3}, {kBark, 72}, {kBody, 36},
                     {kMech, 34}, {kDecay, 5000}, {kDamper, 80}, {kTone, 18}, {kVel, 84}, {kWidth, 40}});
    program("TINE Sparkle", {{kOut, 3.5f}, {kModel, "Tine"}, {kHard, 58}, {kUnison, 2}, {kBark, 44}, {kBody, 30},
                     {kMech, 20}, {kDecay, 8000}, {kDamper, 70}, {kStretch, 42}, {kTone, 30}, {kWidth, 54}});
    program("TINE Hard Bark", {{kOut, 6.5f}, {kModel, "Tine"}, {kHard, 86}, {kUnison, 2}, {kBark, 100}, {kBody, 32},
                     {kMech, 40}, {kDecay, 4000}, {kDamper, 84}, {kTone, 22}, {kVel, 92}, {kWidth, 36}});
    program("TINE Soft Keys", {{kOut, -5}, {kModel, "Tine"}, {kHard, 20}, {kUnison, 5}, {kBark, 12}, {kBody, 44},
                     {kMech, 18}, {kDecay, 9000}, {kDamper, 64}, {kTone, -16}, {kVel, 76}, {kWidth, 58}});
    program("TINE Bell", {{kOut, 2.5f}, {kModel, "Tine"}, {kHard, 50}, {kUnison, 2}, {kBark, 22}, {kBody, 24},
                     {kMech, 14}, {kDecay, 16000}, {kDamper, 34}, {kStretch, 64}, {kTone, 24}, {kWidth, 66}});
    program("TINE Tremolo", {{kOut, 0}, {kModel, "Tine"}, {kHard, 40}, {kUnison, 3}, {kBark, 30}, {kBody, 42},
                     {kMech, 22}, {kDecay, 6500}, {kDamper, 74}, {kTrem, 66}, {kTsync, "On"}, {kTdiv, "1/8"},
                     {kTpan, 20}, {kWidth, 50}});
    program("TINE Vintage Cab", {{kOut, -5.5f}, {kModel, "Tine"}, {kHard, 44}, {kUnison, 6}, {kBark, 38}, {kBody, 56},
                     {kMech, 36}, {kDecay, 6000}, {kDamper, 78}, {kAge, 26}, {kWow, 12}, {kWrate, 0.4f},
                     {kTrem, 30}, {kTpan, 60}, {kWidth, 58}});
    program("TINE Phased", {{kOut, 0.5f}, {kModel, "Tine"}, {kHard, 46}, {kUnison, 22}, {kBark, 40}, {kBody, 38},
                     {kMech, 26}, {kDecay, 7000}, {kDamper, 72}, {kDetune, 10}, {kSeed, 63}, {kDrift, 18},
                     {kWidth, 72}});
    program("TINE Dusty", {{kOut, -4.5f}, {kModel, "Tine"}, {kHard, 36}, {kUnison, 7}, {kBark, 26}, {kBody, 46},
                     {kMech, 54}, {kDecay, 5500}, {kDamper, 80}, {kAge, 44}, {kFlutter, 26}, {kTone, -14},
                     {kWidth, 44}});
    program("TINE Pad", {{kOut, -8}, {kModel, "Tine"}, {kHard, 24}, {kUnison, 9}, {kBark, 16}, {kBody, 52},
                     {kMech, 10}, {kDecay, 20000}, {kDamper, 28}, {kAtk, 320}, {kTone, -18}, {kDrift, 14},
                     {kWidth, 76}});
    program("TINE Chorus", {{kOut, 1}, {kModel, "Tine"}, {kHard, 42}, {kUnison, 30}, {kBark, 32}, {kBody, 40},
                     {kMech, 24}, {kDecay, 8000}, {kDamper, 70}, {kDetune, 8}, {kSeed, 77}, {kTpan, 80},
                     {kTrem, 24}, {kTrate, 0.9f}, {kWidth, 80}});
    program("TINE Mellow", {{kOut, -8}, {kModel, "Tine"}, {kHard, 28}, {kUnison, 4}, {kBark, 20}, {kBody, 50},
                     {kMech, 20}, {kDecay, 9500}, {kDamper, 66}, {kTone, -24}, {kVel, 70}, {kWidth, 54}});
    program("TINE Bite", {{kOut, 8.5f}, {kModel, "Tine"}, {kHard, 78}, {kUnison, 2}, {kBark, 86}, {kBody, 28},
                     {kMech, 44}, {kDecay, 3000}, {kDamper, 90}, {kTone, 36}, {kVel, 88}, {kWidth, 32}});
    program("TINE Octave Ring", {{kOut, 0}, {kModel, "Tine"}, {kHard, 52}, {kUnison, 3}, {kBark, 36}, {kBody, 34},
                     {kMech, 18}, {kDecay, 12000}, {kDamper, 44}, {kStretch, 20}, {kTone, 14}, {kWidth, 62}});
    program("TINE Wet Keys", {{kOut, -8}, {kModel, "Tine"}, {kHard, 34}, {kUnison, 12}, {kBark, 24}, {kBody, 60},
                     {kMech, 22}, {kDecay, 10000}, {kDamper, 56}, {kWow, 26}, {kWrate, 0.75f}, {kFlutter, 10},
                     {kAtk, 60}, {kWidth, 70}});

    // ------------------------------------------------------------ REED
    // The reed piano: a flat reed over a pickup, gritty where the tine is bell-like.
    program("REED Schoolroom", {{kOut, 4}, {kModel, "Reed"}, {kHard, 54}, {kUnison, 3}, {kBark, 40}, {kBody, 42},
                     {kMech, 30}, {kDecay, 4000}, {kDamper, 82}, {kTone, 10}, {kWidth, 44}});
    program("REED Grit", {{kOut, 9.5f}, {kModel, "Reed"}, {kHard, 76}, {kUnison, 2}, {kBark, 78}, {kBody, 36},
                     {kMech, 40}, {kDecay, 3000}, {kDamper, 88}, {kTone, 24}, {kVel, 86}, {kWidth, 38}});
    program("REED Bark", {{kOut, 3.5f}, {kModel, "Reed"}, {kHard, 90}, {kUnison, 2}, {kBark, 88}, {kBody, 54},
                     {kMech, 46}, {kDecay, 3600}, {kDamper, 92}, {kTone, 30}, {kVel, 94}, {kWidth, 34}});
    program("REED Soft Buzz", {{kOut, 0.5f}, {kModel, "Reed"}, {kHard, 26}, {kUnison, 4}, {kBark, 18}, {kBody, 46},
                     {kMech, 22}, {kDecay, 5000}, {kDamper, 76}, {kTone, -14}, {kVel, 74}, {kWidth, 52}});
    program("REED Tremolo", {{kOut, 6}, {kModel, "Reed"}, {kHard, 50}, {kUnison, 3}, {kBark, 44}, {kBody, 44},
                     {kMech, 28}, {kDecay, 4200}, {kDamper, 84}, {kTrem, 72}, {kTsync, "On"}, {kTdiv, "1/16"},
                     {kWidth, 48}});
    program("REED Hollow", {{kOut, -7}, {kModel, "Reed"}, {kHard, 44}, {kUnison, 6}, {kBark, 34}, {kBody, 70},
                     {kMech, 26}, {kDecay, 6000}, {kDamper, 72}, {kStretch, 30}, {kTone, -8}, {kWidth, 58}});
    program("REED Tape Reed", {{kOut, 1}, {kModel, "Reed"}, {kHard, 48}, {kUnison, 8}, {kBark, 38}, {kBody, 48},
                     {kMech, 44}, {kDecay, 4500}, {kDamper, 80}, {kAge, 38}, {kWow, 18}, {kWrate, 0.5f},
                     {kWidth, 46}});
    program("REED Dirty", {{kOut, 8}, {kModel, "Reed"}, {kHard, 82}, {kUnison, 5}, {kBark, 90}, {kBody, 40},
                     {kMech, 58}, {kDecay, 2800}, {kDamper, 90}, {kAge, 30}, {kFlutter, 22}, {kTone, 20},
                     {kWidth, 40}});
    program("REED Sweet", {{kOut, -1.5f}, {kModel, "Reed"}, {kHard, 36}, {kUnison, 10}, {kBark, 24}, {kBody, 52},
                     {kMech, 20}, {kDecay, 6500}, {kDamper, 68}, {kStretch, 60}, {kTone, -4}, {kWidth, 62}});
    program("REED Bass Keys", {{kOut, -6.5f}, {kModel, "Reed"}, {kHard, 64}, {kUnison, 2}, {kBark, 56}, {kBody, 66},
                     {kMech, 34}, {kDecay, 3200}, {kDamper, 94}, {kTone, -22}, {kTrans, -12}, {kWidth, 24}});
    program("REED Bell Reed", {{kOut, 6.5f}, {kModel, "Reed"}, {kHard, 42}, {kUnison, 3}, {kBark, 28}, {kBody, 26},
                     {kMech, 14}, {kDecay, 11000}, {kDamper, 36}, {kStretch, 74}, {kTone, 18}, {kWidth, 66}});
    program("REED Pad", {{kOut, -4.5f}, {kModel, "Reed"}, {kHard, 22}, {kUnison, 12}, {kBark, 20}, {kBody, 56},
                     {kMech, 8}, {kDecay, 18000}, {kDamper, 26}, {kAtk, 420}, {kTone, -20}, {kDrift, 16},
                     {kWidth, 78}});
    program("REED Short Stab", {{kOut, 10.5f}, {kModel, "Reed"}, {kHard, 70}, {kUnison, 2}, {kBark, 60}, {kBody, 34},
                     {kMech, 36}, {kDecay, 900}, {kDamper, 98}, {kTone, 26}, {kVel, 56}, {kWidth, 30}});

    // ------------------------------------------------------------ TOY
    // Metal rods struck by hard hammers: the toy piano, the glockenspiel, the clockwork.
    program("TOY Upright", {{kOut, 6.5f}, {kModel, "Toy"}, {kHard, 70}, {kUnison, 4}, {kBark, 30}, {kBody, 34},
                     {kMech, 48}, {kDecay, 5000}, {kDamper, 60}, {kTone, 16}, {kWidth, 42}});
    program("TOY Tin Keys", {{kOut, 10.5f}, {kModel, "Toy"}, {kHard, 88}, {kUnison, 6}, {kBark, 52}, {kBody, 28},
                     {kMech, 60}, {kDecay, 3000}, {kDamper, 70}, {kTone, 30}, {kWidth, 36}});
    program("TOY Nursery", {{kOut, 2}, {kModel, "Toy"}, {kHard, 60}, {kUnison, 10}, {kBark, 22}, {kBody, 40},
                     {kMech, 42}, {kDecay, 6000}, {kDamper, 56}, {kDetune, 20}, {kSeed, 31}, {kWidth, 54}});
    program("TOY Wind Up", {{kOut, 10.5f}, {kModel, "Toy"}, {kHard, 76}, {kUnison, 3}, {kBark, 34}, {kBody, 24},
                     {kMech, 54}, {kDecay, 2200}, {kDamper, 76}, {kWow, 34}, {kWrate, 1.6f}, {kFlutter, 20},
                     {kWidth, 46}});
    program("TOY Tiny Bells", {{kOut, 7.5f}, {kModel, "Toy"}, {kHard, 54}, {kUnison, 2}, {kBark, 10}, {kBody, 18},
                     {kMech, 26}, {kDecay, 12000}, {kDamper, 22}, {kTone, 24}, {kWidth, 68}});
    program("TOY Clockwork", {{kOut, 10.5f}, {kModel, "Toy"}, {kHard, 94}, {kUnison, 5}, {kBark, 44}, {kBody, 30},
                     {kMech, 74}, {kDecay, 1600}, {kDamper, 84}, {kTone, 34}, {kVel, 44}, {kWidth, 38}});
    program("TOY Box", {{kOut, 1.5f}, {kModel, "Toy"}, {kHard, 66}, {kUnison, 14}, {kBark, 26}, {kBody, 46},
                     {kMech, 44}, {kDecay, 4000}, {kDamper, 64}, {kStretch, 68}, {kAge, 20}, {kWidth, 50}});
    program("TOY Glockenspiel", {{kOut, 2.5f}, {kModel, "Toy"}, {kHard, 82}, {kUnison, 2}, {kBark, 8}, {kBody, 34},
                     {kMech, 20}, {kDecay, 14000}, {kDamper, 18}, {kStretch, 40}, {kTone, 40}, {kWidth, 64}});
    program("TOY Bars and Drift", {{kOut, 2.5f}, {kModel, "Toy"}, {kHard, 58}, {kUnison, 8}, {kBark, 18}, {kBody, 36},
                     {kMech, 30}, {kDecay, 8000}, {kDamper, 40}, {kDrift, 30}, {kDetune, 12}, {kSeed, 47},
                     {kAtk, 24}, {kWidth, 72}});
    program("TOY Plastic", {{kOut, 4.5f}, {kModel, "Toy"}, {kHard, 100}, {kUnison, 7}, {kBark, 66}, {kBody, 52},
                     {kMech, 66}, {kDecay, 1200}, {kDamper, 90}, {kTone, 18}, {kWidth, 34}});

    // ------------------------------------------------------------ WORN
    // Tape that has been through it: wow, flutter, loss, hiss and the odd dropout.
    program("WORN Tape Felt", {{kOut, -4.5f}, {kHard, 32}, {kUnison, 10}, {kBody, 54}, {kMech, 46}, {kDecay, 8000},
                     {kDamper, 74}, {kWow, 30}, {kWrate, 0.45f}, {kFlutter, 24}, {kAge, 42}, {kTone, -16},
                     {kWidth, 50}});
    program("WORN Cassette", {{kOut, 0.5f}, {kHard, 40}, {kUnison, 14}, {kBody, 48}, {kMech, 52}, {kDecay, 6000},
                     {kDamper, 78}, {kWow, 42}, {kWrate, 0.9f}, {kFlutter, 36}, {kAge, 58}, {kWidth, 40}});
    program("WORN Lost Reel", {{kOut, -6}, {kHard, 24}, {kUnison, 18}, {kBody, 58}, {kMech, 40}, {kDecay, 12000},
                     {kDamper, 56}, {kWow, 56}, {kWrate, 0.25f}, {kFlutter, 20}, {kAge, 66}, {kAtk, 90},
                     {kTone, -28}, {kWidth, 62}});
    program("WORN Warped", {{kOut, 0.5f}, {kHard, 36}, {kUnison, 22}, {kBody, 44}, {kMech, 44}, {kDecay, 7000},
                     {kDamper, 76}, {kWow, 74}, {kWrate, 0.6f}, {kFlutter, 30}, {kAge, 48}, {kDetune, 24},
                     {kSeed, 19}, {kWidth, 54}});
    program("WORN Dropout", {{kOut, -1.5f}, {kHard, 44}, {kUnison, 12}, {kBody, 50}, {kMech, 50}, {kDecay, 6500},
                     {kDamper, 80}, {kWow, 24}, {kFlutter, 44}, {kAge, 86}, {kTone, -10}, {kWidth, 44}});
    program("WORN Attic Reel", {{kOut, -5.5f}, {kModel, "Tine"}, {kHard, 38}, {kUnison, 9}, {kBark, 30}, {kBody, 52},
                     {kMech, 48}, {kDecay, 7000}, {kDamper, 72}, {kWow, 34}, {kWrate, 0.35f}, {kFlutter, 26},
                     {kAge, 54}, {kWidth, 56}});
    program("WORN Slow Wow", {{kOut, -5.5f}, {kHard, 28}, {kUnison, 16}, {kBody, 56}, {kMech, 36}, {kDecay, 14000},
                     {kDamper, 50}, {kWow, 90}, {kWrate, 0.12f}, {kFlutter, 8}, {kAge, 32}, {kAtk, 140},
                     {kTone, -22}, {kWidth, 66}});
    program("WORN Damaged", {{kOut, 5}, {kModel, "Reed"}, {kHard, 62}, {kUnison, 20}, {kBark, 62}, {kBody, 42},
                     {kMech, 62}, {kDecay, 3600}, {kDamper, 86}, {kWow, 48}, {kWrate, 1.4f}, {kFlutter, 56},
                     {kAge, 72}, {kWidth, 42}});
    program("WORN Second Hand", {{kOut, -4.5f}, {kHard, 48}, {kUnison, 26}, {kBody, 62}, {kMech, 58}, {kDecay, 5500},
                     {kDamper, 82}, {kStretch, 72}, {kDetune, 30}, {kSeed, 67}, {kAge, 40}, {kWow, 16},
                     {kWidth, 48}});
    program("WORN Rust", {{kOut, 5}, {kModel, "Toy"}, {kHard, 72}, {kUnison, 12}, {kBark, 48}, {kBody, 38},
                     {kMech, 70}, {kDecay, 2600}, {kDamper, 74}, {kAge, 62}, {kFlutter, 40}, {kWow, 22},
                     {kWidth, 44}});
    program("WORN Old Radio", {{kOut, 3.5f}, {kHard, 56}, {kUnison, 14}, {kBody, 34}, {kMech, 42}, {kDecay, 5000},
                     {kDamper, 80}, {kAge, 92}, {kTone, -46}, {kWow, 20}, {kFlutter, 18}, {kWidth, 12}});
    program("WORN Wobble Keys", {{kOut, 1}, {kHard, 34}, {kUnison, 18}, {kBody, 46}, {kMech, 38}, {kDecay, 9000},
                     {kDamper, 66}, {kWow, 62}, {kWrate, 2.2f}, {kFlutter, 32}, {kAge, 36}, {kTpan, 50},
                     {kTrem, 26}, {kWidth, 58}});
    program("WORN Decayed Tine", {{kOut, -5.5f}, {kModel, "Tine"}, {kHard, 30}, {kUnison, 7}, {kBark, 22}, {kBody, 44},
                     {kMech, 34}, {kDecay, 9000}, {kDamper, 60}, {kAge, 70}, {kWow, 28}, {kWrate, 0.3f},
                     {kTone, -30}, {kAtk, 70}, {kWidth, 60}});
    program("WORN Faded Reed", {{kOut, 0}, {kModel, "Reed"}, {kHard, 40}, {kUnison, 11}, {kBark, 30}, {kBody, 48},
                     {kMech, 40}, {kDecay, 4800}, {kDamper, 78}, {kAge, 64}, {kFlutter, 28}, {kTone, -24},
                     {kWidth, 52}});
    program("WORN Video Tape", {{kOut, -3}, {kHard, 50}, {kUnison, 24}, {kBody, 52}, {kMech, 54}, {kDecay, 6000},
                     {kDamper, 76}, {kWow, 38}, {kWrate, 3.4f}, {kFlutter, 48}, {kAge, 56}, {kTone, -12},
                     {kWidth, 46}});

    // ------------------------------------------------------------ DREAM
    // Keys a long way off: slow attacks, long rings, pitch that will not sit still.
    program("DREAM Keys", {{kOut, -3}, {kHard, 20}, {kUnison, 16}, {kBody, 50}, {kMech, 16}, {kDecay, 18000},
                     {kDamper, 30}, {kAtk, 180}, {kDrift, 24}, {kTone, -20}, {kWidth, 74}});
    program("DREAM Slow Bloom", {{kOut, -3.5f}, {kHard, 16}, {kUnison, 20}, {kBody, 56}, {kMech, 10}, {kDecay, 22000},
                     {kDamper, 22}, {kAtk, 900}, {kDrift, 20}, {kWow, 14}, {kTone, -26}, {kWidth, 80}});
    program("DREAM Reverse Swell", {{kOut, 0}, {kModel, "Tine"}, {kHard, 22}, {kUnison, 10}, {kBark, 14},
                     {kBody, 46}, {kMech, 8}, {kDecay, 16000}, {kDamper, 20}, {kAtk, 2400}, {kDrift, 18},
                     {kTone, -14}, {kWidth, 82}});
    program("DREAM Underwater", {{kOut, -6}, {kHard, 14}, {kUnison, 24}, {kBody, 62}, {kMech, 12}, {kDecay, 15000},
                     {kDamper, 34}, {kAtk, 320}, {kWow, 46}, {kWrate, 0.2f}, {kAge, 44}, {kTone, -44},
                     {kWidth, 70}});
    program("DREAM Memory", {{kOut, -2.5f}, {kHard, 26}, {kUnison, 14}, {kBody, 52}, {kMech, 24}, {kDecay, 13000},
                     {kDamper, 44}, {kAtk, 60}, {kDetune, 18}, {kSeed, 83}, {kDrift, 16}, {kAge, 34},
                     {kWidth, 68}});
    program("DREAM Halflight", {{kOut, 3}, {kModel, "Toy"}, {kHard, 44}, {kUnison, 8}, {kBark, 12}, {kBody, 30},
                     {kMech, 14}, {kDecay, 20000}, {kDamper, 16}, {kAtk, 140}, {kDrift, 28}, {kTone, -8},
                     {kWidth, 78}});
    program("DREAM Sleepwalk", {{kOut, -4.5f}, {kHard, 18}, {kUnison, 28}, {kBody, 58}, {kMech, 18}, {kDecay, 17000},
                     {kDamper, 28}, {kAtk, 480}, {kDetune, 26}, {kSeed, 7}, {kWow, 24}, {kWrate, 0.3f},
                     {kTone, -30}, {kWidth, 84}});
    program("DREAM Drift Keys", {{kOut, -1}, {kHard, 30}, {kUnison, 12}, {kBody, 48}, {kMech, 22}, {kDecay, 12000},
                     {kDamper, 40}, {kAtk, 30}, {kDrift, 48}, {kFlutter, 16}, {kWidth, 72}});
    program("DREAM Detuned", {{kOut, -1.5f}, {kModel, "Reed"}, {kHard, 24}, {kUnison, 34}, {kBark, 18}, {kBody, 50},
                     {kMech, 14}, {kDecay, 14000}, {kDamper, 26}, {kAtk, 240}, {kDetune, 40}, {kSeed, 53},
                     {kTone, -18}, {kWidth, 80}});
    program("DREAM Soft Focus", {{kOut, -3.5f}, {kHard, 12}, {kUnison, 18}, {kBody, 54}, {kMech, 10}, {kDecay, 19000},
                     {kDamper, 24}, {kAtk, 620}, {kAge, 52}, {kTone, -38}, {kDrift, 14}, {kWidth, 76}});
    program("DREAM Night Drift", {{kOut, -3}, {kModel, "Tine"}, {kHard, 28}, {kUnison, 16}, {kBark, 20},
                     {kBody, 44}, {kMech, 16}, {kDecay, 18000}, {kDamper, 22}, {kAtk, 200}, {kDrift, 36},
                     {kWow, 18}, {kTpan, 60}, {kTrem, 20}, {kTrate, 0.35f}, {kWidth, 86}});
    program("DREAM Fog", {{kOut, -6}, {kHard, 10}, {kUnison, 22}, {kBody, 66}, {kMech, 8}, {kDecay, 24000},
                     {kDamper, 18}, {kAtk, 1400}, {kAge, 60}, {kWow, 30}, {kWrate, 0.15f}, {kTone, -50},
                     {kWidth, 82}});
    program("DREAM Ghost Notes", {{kOut, 0}, {kHard, 34}, {kUnison, 10}, {kBody, 42}, {kMech, 62}, {kDecay, 11000},
                     {kDamper, 48}, {kAtk, 14}, {kDrift, 22}, {kVel, 92}, {kTone, -24}, {kWidth, 70}});

    // ------------------------------------------------------------ PAD
    // Held chords: the keys as a bed, the strike almost gone.
    program("PAD Felt Pad", {{kOut, -4.5f}, {kHard, 16}, {kUnison, 18}, {kBody, 56}, {kMech, 6}, {kDecay, 26000},
                     {kDamper, 14}, {kAtk, 700}, {kTone, -24}, {kDrift, 12}, {kWidth, 82}});
    program("PAD Tine Bed", {{kOut, -6.5f}, {kModel, "Tine"}, {kHard, 20}, {kUnison, 12}, {kBark, 14}, {kBody, 48},
                     {kMech, 6}, {kDecay, 24000}, {kDamper, 12}, {kAtk, 820}, {kTone, -16}, {kDrift, 16},
                     {kWidth, 84}});
    program("PAD Reed Bed", {{kOut, -2.5f}, {kModel, "Reed"}, {kHard, 18}, {kUnison, 14}, {kBark, 16}, {kBody, 52},
                     {kMech, 6}, {kDecay, 20000}, {kDamper, 14}, {kAtk, 1000}, {kTone, -20}, {kDrift, 14},
                     {kWidth, 80}});
    program("PAD Glass Bed", {{kOut, 7}, {kModel, "Toy"}, {kHard, 36}, {kUnison, 8}, {kBark, 10}, {kBody, 26},
                     {kMech, 6}, {kDecay, 28000}, {kDamper, 10}, {kAtk, 560}, {kStretch, 36}, {kTone, 8},
                     {kWidth, 86}});
    program("PAD Breathing", {{kOut, -3}, {kHard, 14}, {kUnison, 26}, {kBody, 58}, {kMech, 6}, {kDecay, 22000},
                     {kDamper, 16}, {kAtk, 900}, {kTrem, 34}, {kTrate, 0.28f}, {kTpan, 50}, {kTone, -28},
                     {kWidth, 84}});
    program("PAD Deep Bed", {{kOut, -13}, {kHard, 12}, {kUnison, 16}, {kBody, 76}, {kMech, 6}, {kDecay, 30000},
                     {kDamper, 10}, {kAtk, 1200}, {kTone, -44}, {kTrans, -12}, {kWidth, 70}});
    program("PAD Shimmer", {{kOut, 6.5f}, {kModel, "Toy"}, {kHard, 48}, {kUnison, 20}, {kBark, 14}, {kBody, 30},
                     {kMech, 6}, {kDecay, 26000}, {kDamper, 12}, {kAtk, 420}, {kDetune, 16}, {kSeed, 29},
                     {kStretch, 64}, {kTone, 14}, {kWidth, 88}});
    program("PAD Cloud", {{kOut, -4.5f}, {kHard, 10}, {kUnison, 30}, {kBody, 62}, {kMech, 6}, {kDecay, 28000},
                     {kDamper, 12}, {kAtk, 1800}, {kDetune, 22}, {kSeed, 97}, {kDrift, 20}, {kTone, -34},
                     {kWidth, 86}});
    program("PAD Strings", {{kOut, -2}, {kHard, 14}, {kUnison, 36}, {kBody, 54}, {kMech, 6}, {kDecay, 24000},
                     {kDamper, 14}, {kAtk, 1100}, {kStretch, 58}, {kDetune, 12}, {kSeed, 37}, {kTone, -12},
                     {kWidth, 84}});
    program("PAD Swell", {{kOut, 0.5f}, {kModel, "Tine"}, {kHard, 24}, {kUnison, 10}, {kBark, 24}, {kBody, 46},
                     {kMech, 6}, {kDecay, 18000}, {kDamper, 16}, {kAtk, 2800}, {kTone, -10}, {kDrift, 18},
                     {kWidth, 78}});
    program("PAD Drone Keys", {{kOut, -10}, {kHard, 18}, {kUnison, 24}, {kBody, 68}, {kMech, 6}, {kDecay, 30000},
                     {kDamper, 8}, {kAtk, 340}, {kWow, 20}, {kWrate, 0.1f}, {kTone, -30}, {kWidth, 76}});
    program("PAD Worn Pad", {{kOut, -4.5f}, {kHard, 16}, {kUnison, 22}, {kBody, 58}, {kMech, 6}, {kDecay, 22000},
                     {kDamper, 14}, {kAtk, 760}, {kAge, 56}, {kWow, 26}, {kWrate, 0.22f}, {kFlutter, 18},
                     {kTone, -36}, {kWidth, 82}});

    // ------------------------------------------------------------ LOFI
    // Narrow, hissy, and taken down a generation or two.
    program("LOFI Upright", {{kOut, 1.5f}, {kHard, 44}, {kUnison, 12}, {kBody, 42}, {kMech, 50}, {kDecay, 5000},
                     {kDamper, 82}, {kAge, 60}, {kFlutter, 24}, {kTone, -18}, {kWidth, 18}});
    program("LOFI Dusty Loop", {{kOut, 4.5f}, {kHard, 52}, {kUnison, 16}, {kBody, 38}, {kMech, 58}, {kDecay, 3200},
                     {kDamper, 88}, {kAge, 70}, {kWow, 26}, {kWrate, 1.1f}, {kFlutter, 34}, {kWidth, 22}});
    program("LOFI Bedroom Tape", {{kOut, -1.5f}, {kHard, 30}, {kUnison, 14}, {kBody, 48}, {kMech, 44}, {kDecay, 7000},
                     {kDamper, 76}, {kAge, 52}, {kWow, 20}, {kWrate, 0.55f}, {kTone, -24}, {kWidth, 26}});
    program("LOFI AM Radio", {{kOut, 5}, {kModel, "Reed"}, {kHard, 58}, {kUnison, 10}, {kBark, 48}, {kBody, 34},
                     {kMech, 46}, {kDecay, 3000}, {kDamper, 86}, {kAge, 94}, {kTone, -52}, {kWidth, 8}});
    program("LOFI Sampler Keys", {{kOut, 5}, {kModel, "Tine"}, {kHard, 62}, {kUnison, 6}, {kBark, 40}, {kBody, 30},
                     {kMech, 36}, {kDecay, 2600}, {kDamper, 90}, {kAge, 46}, {kTone, 12}, {kVel, 30},
                     {kWidth, 20}});
    program("LOFI Crushed Felt", {{kOut, -2}, {kHard, 22}, {kUnison, 18}, {kBody, 50}, {kMech, 64}, {kDecay, 4400},
                     {kDamper, 84}, {kAge, 76}, {kFlutter, 42}, {kDetune, 16}, {kSeed, 71}, {kTone, -32},
                     {kWidth, 16}});
    program("LOFI Mono Tape", {{kOut, 0}, {kHard, 40}, {kUnison, 20}, {kBody, 44}, {kMech, 48}, {kDecay, 6000},
                     {kDamper, 80}, {kAge, 64}, {kWow, 32}, {kWrate, 0.7f}, {kFlutter, 28}, {kWidth, 0}});
    program("LOFI Thin Keys", {{kOut, 5.5f}, {kModel, "Toy"}, {kHard, 84}, {kUnison, 8}, {kBark, 56}, {kBody, 44},
                     {kMech, 56}, {kDecay, 2800}, {kDamper, 86}, {kAge, 40}, {kTone, 22}, {kWidth, 14}});
    program("LOFI Cheap Reel", {{kOut, 5.5f}, {kHard, 48}, {kUnison, 24}, {kBody, 40}, {kMech, 52}, {kDecay, 4000},
                     {kDamper, 84}, {kAge, 82}, {kWow, 44}, {kWrate, 1.9f}, {kFlutter, 50}, {kWidth, 24}});
    program("LOFI Hiss and Keys", {{kOut, -1}, {kHard, 26}, {kUnison, 10}, {kBody, 46}, {kMech, 40}, {kDecay, 9000},
                     {kDamper, 70}, {kAge, 100}, {kTone, -20}, {kAtk, 40}, {kWidth, 30}});

    // ------------------------------------------------------------ FX
    // The inside of the instrument, and the instrument coming apart.
    program("FX Prepared Mess", {{kOut, 7.5f}, {kHard, 94}, {kUnison, 44}, {kBody, 36}, {kMech, 90}, {kDecay, 700},
                     {kDamper, 96}, {kStretch, 96}, {kDetune, 60}, {kSeed, 13}, {kTone, 20}, {kWidth, 60}});
    program("FX Inside the Box", {{kOut, -12.5f}, {kHard, 66}, {kUnison, 30}, {kBody, 90}, {kMech, 100}, {kDecay, 2400},
                     {kDamper, 60}, {kStretch, 84}, {kTone, -14}, {kVel, 100}, {kWidth, 70}});
    program("FX Harmonic Cloud", {{kOut, 10.5f}, {kModel, "Toy"}, {kHard, 30}, {kUnison, 50}, {kBark, 20}, {kBody, 24},
                     {kMech, 20}, {kDecay, 30000}, {kDamper, 8}, {kAtk, 1100}, {kStretch, 100}, {kDrift, 44},
                     {kDetune, 50}, {kSeed, 89}, {kWidth, 90}});
    program("FX Knock and Ring", {{kOut, -11}, {kHard, 100}, {kUnison, 6}, {kBody, 80}, {kMech, 96}, {kDecay, 16000},
                     {kDamper, 30}, {kTone, -6}, {kVel, 100}, {kWidth, 54}});
    program("FX Metal Mute", {{kOut, 8}, {kModel, "Reed"}, {kHard, 96}, {kUnison, 2}, {kBark, 100}, {kBody, 46},
                     {kMech, 80}, {kDecay, 800}, {kDamper, 100}, {kTone, 44}, {kVel, 100}, {kWidth, 26}});
    program("FX Sub Thud", {{kOut, -17}, {kHard, 60}, {kUnison, 4}, {kBody, 96}, {kMech, 88}, {kDecay, 2000},
                     {kDamper, 92}, {kTone, -60}, {kTrans, -24}, {kWidth, 20}});
    program("FX Tuning Fork", {{kOut, 3.5f}, {kModel, "Toy"}, {kHard, 40}, {kUnison, 0}, {kBark, 0}, {kBody, 0},
                     {kMech, 0}, {kDecay, 30000}, {kDamper, 0}, {kStretch, 0}, {kTone, 10}, {kVel, 0},
                     {kWidth, 0}});
    program("FX Broken Machine", {{kOut, 1}, {kModel, "Tine"}, {kHard, 88}, {kUnison, 40}, {kBark, 94}, {kBody, 60},
                     {kMech, 84}, {kDecay, 1500}, {kDamper, 88}, {kWow, 100}, {kWrate, 4.4f}, {kFlutter, 100},
                     {kAge, 78}, {kTrem, 80}, {kTrate, 11}, {kTpan, 70}, {kWidth, 92}});
}

#endif // FELT_PROGRAMS_H
