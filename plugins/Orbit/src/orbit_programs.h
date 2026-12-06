// orbit_programs.h - Orbit's factory bank: Init and 127 programs in nine categories.
//
// SPDX-License-Identifier: MIT
//
// Included once, at the end of Orbit.cpp. Every program is the Init patch (the parameter
// defaults) with the parameters it lists changed, and its matrix slots from Mod 1 on, so a row
// names only what makes the sound and cannot be the wrong length. A program stops at the last
// matrix slot: Steal, Dice and Dice Mode belong to the player and keep their values across a
// program change. Operator parameters read as aRatio (Ratio A) .. dPan (Pan D); choices are
// given by their labels.

void Orbit::addPrograms()
{
    program("Init", {});

    // Keyboards: electric pianos, a funk snap, harpsichord, celesta, organs.

    program("KEYS Tine Keys", {{kAlgo, "Twins"}, {kFb, 20}, {kSpread, 30}, {kCut, 18000}, {kRes, 10},
             {aDec, 1800}, {aSus, 60}, {aRel, 600}, {aVel, 40}, {aPan, -20},
             {bLvl, 60}, {bDec, 900}, {bSus, 30}, {bRel, 600}, {bVel, 70},
             {cLvl, 100}, {cDec, 1800}, {cSus, 60}, {cRel, 600}, {cVel, 40}, {cPan, 20},
             {dLvl, 45}, {dDec, 500}, {dSus, 20}, {dRel, 600}, {dVel, 70}});

    program("KEYS Bright Tines", {{kAlgo, "Twins"}, {kSpread, 25}, {kCut, 16000},
             {aAtk, 1}, {aDec, 3500}, {aSus, 15}, {aRel, 450}, {aVel, 50}, {aPan, -15},
             {bLvl, 32}, {bAtk, 1}, {bDec, 900}, {bSus, 10}, {bRel, 450}, {bVel, 75}, {bKey, -25},
             {cFine, 4}, {cLvl, 55}, {cAtk, 1}, {cDec, 2200}, {cSus, 10}, {cRel, 450}, {cVel, 60}, {cPan, 15},
             {dRatio, "x14"}, {dLvl, 30}, {dAtk, 0.5}, {dDec, 220}, {dSus, 0}, {dVel, 85}, {dKey, -35}});

    program("KEYS Stereo Trem", {{kAlgo, "Twins"}, {kSpread, 10}, {kCut, 7000},
             {aAtk, 1}, {aDec, 4000}, {aSus, 30}, {aRel, 500}, {aVel, 45},
             {bLvl, 22}, {bAtk, 1}, {bDec, 1500}, {bSus, 15}, {bRel, 500}, {bVel, 80}, {bKey, -20},
             {cFine, -3}, {cLvl, 40}, {cAtk, 1}, {cDec, 3000}, {cSus, 20}, {cRel, 500}, {cVel, 50},
             {dRatio, "x14"}, {dLvl, 12}, {dAtk, 0.5}, {dDec, 150}, {dSus, 0}, {dVel, 80}, {dKey, -30},
             {kL2Rate, 4.5}, {kL2Shape, "Sine"}},
            {M{"LFO 2", "Pan", 70}});

    program("KEYS Reed Bark", {{kAlgo, "Twins"}, {kSpread, 15}, {kCut, 5500}, {kRes, 10}, {kFtype, "LP 12"},
             {aAtk, 1}, {aDec, 2500}, {aSus, 35}, {aRel, 250}, {aVel, 55},
             {bLvl, 35}, {bAtk, 1}, {bDec, 700}, {bSus, 20}, {bRel, 250}, {bVel, 95}, {bKey, -20},
             {cLvl, 35}, {cWave, "Half"}, {cAtk, 1}, {cDec, 1800}, {cSus, 30}, {cRel, 250}, {cVel, 55},
             {dRatio, "x3"}, {dLvl, 12}, {dDec, 400}, {dSus, 10}, {dVel, 80}});

    program("KEYS Funk Snap", {{kAlgo, "Fork"}, {kCut, 2500}, {kRes, 25}, {kFtype, "LP 12"}, {kFenv, 45},
             {aAtk, 0.5}, {aDec, 1500}, {aSus, 30}, {aRel, 60}, {aVel, 60},
             {bLvl, 50}, {bAtk, 0.5}, {bDec, 500}, {bSus, 25}, {bRel, 60}, {bVel, 70},
             {cRatio, "x3"}, {cLvl, 22}, {cAtk, 0.5}, {cDec, 300}, {cSus, 15}, {cRel, 60}, {cVel, 60},
             {dLvl, 25}, {dAtk, 0.5}, {dDec, 300}, {dSus, 0}, {dRel, 60},
             {kMatk, 0.5}, {kMdec, 350}, {kMsus, 10}, {kMrel, 100}});

    program("KEYS Harpsichord", {{kOut, -1.5}, {kAlgo, "Twins"}, {kSpread, 15}, {kCut, 14000},
             {aAtk, 0.5}, {aDec, 2800}, {aSus, 0}, {aRel, 180}, {aVel, 10}, {aPan, -15},
             {bRatio, "x3"}, {bLvl, 30}, {bAtk, 0.5}, {bDec, 1500}, {bSus, 5}, {bRel, 180}, {bVel, 20}, {bKey, -15},
             {cRatio, "x2"}, {cFine, 3}, {cLvl, 45}, {cAtk, 0.5}, {cDec, 2200}, {cSus, 0}, {cRel, 180}, {cVel, 10},
             {cPan, 15},
             {dRatio, "x5"}, {dLvl, 25}, {dAtk, 0.5}, {dDec, 900}, {dSus, 0}, {dVel, 20}, {dKey, -20}});

    program("KEYS Toy Piano", {{kAlgo, "Twins"}, {kTrans, 12}, {kCut, 12000},
             {aAtk, 0.5}, {aDec, 1400}, {aSus, 0}, {aRel, 400}, {aVel, 40},
             {bRatio, "x3.5"}, {bLvl, 25}, {bAtk, 0.5}, {bDec, 250}, {bSus, 0}, {bVel, 60},
             {cRatio, "x3"}, {cFine, 30}, {cLvl, 30}, {cAtk, 0.5}, {cDec, 500}, {cSus, 0}, {cRel, 300}, {cVel, 40},
             {dRatio, "x5"}, {dLvl, 15}, {dAtk, 0.5}, {dDec, 200}, {dSus, 0}});

    program("KEYS Celesta", {{kAlgo, "Twins"}, {kTrans, 12}, {kSpread, 20},
             {aAtk, 0.5}, {aDec, 2600}, {aSus, 0}, {aRel, 900}, {aVel, 40},
             {bRatio, "x4"}, {bLvl, 18}, {bAtk, 0.5}, {bDec, 350}, {bSus, 0}, {bVel, 60},
             {cRatio, "x2"}, {cLvl, 25}, {cAtk, 0.5}, {cDec, 1500}, {cSus, 0}, {cRel, 700}, {cVel, 40},
             {dLvl, 10}, {dDec, 600}, {dSus, 0}});

    program("KEYS FM Grand", {{kAlgo, "Twins"}, {kSpread, 20}, {kCut, 12000},
             {aAtk, 0.5}, {aDec, 6000}, {aSus, 0}, {aRel, 700}, {aVel, 65},
             {bLvl, 40}, {bAtk, 0.5}, {bDec, 1500}, {bSus, 0}, {bRel, 700}, {bVel, 80}, {bKey, -30},
             {cRatio, "x2"}, {cFine, 3}, {cLvl, 30}, {cAtk, 0.5}, {cDec, 3500}, {cSus, 0}, {cRel, 700}, {cVel, 60},
             {dRatio, "x7"}, {dLvl, 18}, {dAtk, 0.5}, {dDec, 200}, {dSus, 0}, {dVel, 90}, {dKey, -30}});

    program("KEYS Chorus Tines", {{kAlgo, "Twins"}, {kSpread, 55}, {kCut, 14000},
             {aAtk, 0.5}, {aDec, 3000}, {aSus, 25}, {aRel, 350}, {aVel, 60}, {aPan, -30},
             {bLvl, 45}, {bAtk, 0.5}, {bDec, 500}, {bSus, 12}, {bRel, 350}, {bVel, 90}, {bKey, -25},
             {cFine, 7}, {cLvl, 60}, {cAtk, 0.5}, {cDec, 2600}, {cSus, 20}, {cRel, 350}, {cVel, 60}, {cPan, 30},
             {dRatio, "x3"}, {dLvl, 20}, {dAtk, 0.5}, {dDec, 300}, {dSus, 5}, {dVel, 90},
             {kL2Rate, 0.8}, {kL2Shape, "Sine"}},
            {M{"LFO 2", "Pan", 30}});

    program("KEYS Soft Felt", {{kAlgo, "Twins"}, {kSpread, 10}, {kCut, 2200},
             {aAtk, 6}, {aDec, 4500}, {aSus, 0}, {aRel, 600}, {aVel, 70},
             {bLvl, 14}, {bAtk, 4}, {bDec, 800}, {bSus, 0}, {bVel, 60},
             {cFine, -4}, {cLvl, 25}, {cAtk, 8}, {cDec, 3000}, {cSus, 0}, {cRel, 600}, {cVel, 70},
             {dRatio, "x4"}, {dLvl, 10}, {dAtk, 0.5}, {dDec, 40}, {dSus, 0}});

    program("KEYS Crystal EP", {{kOut, 0.5}, {kAlgo, "Twins"}, {kSpread, 30}, {kCut, 16000},
             {aAtk, 1}, {aDec, 3500}, {aSus, 20}, {aRel, 600}, {aVel, 50},
             {bLvl, 28}, {bAtk, 1}, {bDec, 1000}, {bSus, 10}, {bVel, 75}, {bKey, -20},
             {cRatio, "x3"}, {cLvl, 30}, {cAtk, 0.5}, {cDec, 1200}, {cSus, 0}, {cRel, 600}, {cVel, 60},
             {dRatio, "x7"}, {dLvl, 25}, {dAtk, 0.5}, {dDec, 900}, {dSus, 0}, {dVel, 70}, {dKey, -30}});

    program("KEYS Jazz Organ", {{kOut, -1}, {kAlgo, "Organ"}, {kFb, 8}, {kSpread, 10},
             {aRatio, "x0.5"}, {aLvl, 60}, {aAtk, 3}, {aRel, 40}, {aPan, -10},
             {bLvl, 80}, {bAtk, 3}, {bRel, 40},
             {cRatio, "x1.5"}, {cLvl, 45}, {cAtk, 3}, {cRel, 40}, {cPan, 10},
             {dRatio, "x3"}, {dLvl, 55}, {dAtk, 0.5}, {dDec, 350}, {dSus, 0}, {dRel, 40},
             {kL1Rate, 6.8}},
            {M{"LFO 1", "Pitch", 1}});

    program("KEYS Rock Organ", {{kOut, -0.5}, {kAlgo, "Crown"}, {kFb, 40}, {kSpread, 20}, {kCut, 9000},
             {aRatio, "x0.5"}, {aLvl, 60}, {aRel, 60},
             {bLvl, 75}, {bRel, 60},
             {cRatio, "x2"}, {cLvl, 50}, {cRel, 60},
             {dLvl, 18}, {dRel, 60},
             {kL1Rate, 6.5}, {kL2Rate, 6}, {kL2Shape, "Sine"}},
            {M{"LFO 1", "Pitch", 1}, M{"LFO 2", "Pan", 40}, M{"Wheel", "Index", 60}});

    program("KEYS Church Organ", {{kAlgo, "Organ"}, {kSpread, 25}, {kCut, 12000},
             {aRatio, "x0.5"}, {aLvl, 55}, {aAtk, 60}, {aRel, 600},
             {bLvl, 70}, {bAtk, 60}, {bRel, 600},
             {cRatio, "x2"}, {cLvl, 50}, {cAtk, 60}, {cRel, 600},
             {dRatio, "x4"}, {dLvl, 30}, {dAtk, 60}, {dRel, 600}});

    program("KEYS Musette", {{kAlgo, "Organ"}, {kSpread, 10}, {kCut, 4500}, {kRes, 5},
             {aLvl, 55}, {aWave, "Saw"}, {aAtk, 25}, {aRel, 150}, {aPan, -20},
             {bFine, 9}, {bLvl, 55}, {bWave, "Saw"}, {bAtk, 25}, {bRel, 150}, {bPan, 20},
             {cRatio, "x2"}, {cLvl, 20}, {cWave, "Square"}, {cAtk, 25}, {cRel, 150},
             {dRatio, "x0.5"}, {dLvl, 30}, {dAtk, 25}, {dRel, 150}});

    program("KEYS Lo-Fi Keys", {{kAlgo, "Twins"}, {kSpread, 20}, {kCut, 3200}, {kRes, 10}, {kFtype, "LP 12"},
             {aAtk, 1}, {aDec, 3000}, {aSus, 25}, {aRel, 400}, {aVel, 50},
             {bLvl, 25}, {bAtk, 1}, {bDec, 900}, {bSus, 10}, {bVel, 70},
             {cFine, -6}, {cLvl, 40}, {cAtk, 1}, {cDec, 2500}, {cSus, 20}, {cRel, 400}, {cVel, 50},
             {dRatio, "x2"}, {dLvl, 10}, {dDec, 500}, {dSus, 5},
             {kL2Rate, 0.7}, {kL2Shape, "Drift"}},
            {M{"LFO 2", "Pitch", 1}});

    program("KEYS Drawbars", {{kOut, -2}, {kAlgo, "Organ"}, {kFb, 15}, {kSpread, 20}, {kCut, 18000},
             {aRatio, "x0.5"}, {aLvl, 70}, {aDec, 50}, {aRel, 60}, {aPan, -10},
             {bLvl, 100}, {bDec, 50}, {bRel, 60},
             {cRatio, "x2"}, {cLvl, 60}, {cDec, 50}, {cRel, 60}, {cPan, 10},
             {dRatio, "x3"}, {dLvl, 40}, {dDec, 50}, {dRel, 60},
             {kL1Rate, 6}},
            {M{"LFO 1", "Pitch", 1}});

    // Bells and mallets.

    program("BELL Glass Bell", {{kAlgo, "Twins"}, {kSpread, 40}, {kCut, 18000},
             {aAtk, 1}, {aDec, 4000}, {aSus, 0}, {aRel, 3000}, {aVel, 30}, {aPan, -25},
             {bRatio, "x3.5"}, {bLvl, 55}, {bAtk, 1}, {bDec, 2500}, {bSus, 0}, {bRel, 3000}, {bVel, 60}, {bKey, -20},
             {cRatio, "x2"}, {cFine, 7}, {cLvl, 70}, {cAtk, 1}, {cDec, 2200}, {cSus, 0}, {cRel, 2500}, {cVel, 40},
             {cPan, 25},
             {dRatio, "x7"}, {dLvl, 35}, {dAtk, 1}, {dDec, 900}, {dSus, 0}, {dRel, 1500}, {dVel, 70}, {dKey, -30},
             {kL1Rate, 5}, {kL2Rate, 0.2}});

    program("BELL Mallet Drop", {{kOut, 2}, {kAlgo, "Twins"}, {kFb, 10}, {kSpread, 40}, {kCut, 16000},
             {aAtk, 0.5}, {aDec, 700}, {aSus, 0}, {aRel, 700}, {aVel, 40}, {aPan, -15},
             {bRatio, "x4"}, {bLvl, 45}, {bAtk, 0.5}, {bDec, 120}, {bSus, 0}, {bRel, 120}, {bVel, 80}, {bKey, -20},
             {cRatio, "x3"}, {cLvl, 45}, {cAtk, 0.5}, {cDec, 300}, {cSus, 0}, {cRel, 300}, {cVel, 50}, {cKey, -20},
             {cPan, 15},
             {dRatio, "x10"}, {dLvl, 25}, {dAtk, 0.5}, {dDec, 60}, {dSus, 0}, {dRel, 60}, {dVel, 80}, {dKey, -40}});

    program("BELL Tubular", {{kAlgo, "Fork"}, {kTrans, -12}, {kSpread, 20},
             {aAtk, 0.5}, {aDec, 9000}, {aSus, 0}, {aRel, 5000}, {aVel, 40},
             {bRatio, "x3.5"}, {bLvl, 40}, {bAtk, 0.5}, {bDec, 6000}, {bSus, 0}, {bRel, 4000}, {bVel, 60}, {bKey, -20},
             {cRatio, "x1.5"}, {cFine, -25}, {cLvl, 25}, {cAtk, 0.5}, {cDec, 4000}, {cSus, 0}, {cRel, 3000},
             {dRatio, "x5"}, {dLvl, 20}, {dAtk, 0.5}, {dDec, 2000}, {dSus, 0}, {dVel, 70}});

    program("BELL Church Bell", {{kOut, 1}, {kAlgo, "Crown"}, {kTrans, -12}, {kSpread, 30},
             {aRatio, "x0.5"}, {aLvl, 55}, {aAtk, 0.5}, {aDec, 10000}, {aSus, 0}, {aRel, 6000}, {aVel, 30},
             {bFine, 316}, {bLvl, 45}, {bAtk, 0.5}, {bDec, 7000}, {bSus, 0}, {bRel, 6000}, {bVel, 30},
             {cRatio, "x2"}, {cLvl, 50}, {cAtk, 0.5}, {cDec, 6000}, {cSus, 0}, {cRel, 5000}, {cVel, 30},
             {dRatio, "x3.5"}, {dFine, 30}, {dLvl, 30}, {dAtk, 0.5}, {dDec, 3000}, {dSus, 0}, {dRel, 3000},
             {dVel, 60}});

    program("BELL Vibraphone", {{kAlgo, "Twins"}, {kSpread, 15}, {kCut, 14000},
             {aAtk, 0.5}, {aDec, 5000}, {aSus, 0}, {aRel, 1200}, {aVel, 55},
             {bRatio, "x4"}, {bLvl, 18}, {bAtk, 0.5}, {bDec, 250}, {bSus, 0}, {bVel, 80},
             {cRatio, "x4"}, {cLvl, 15}, {cAtk, 0.5}, {cDec, 1200}, {cSus, 0}, {cRel, 800}, {cVel, 50},
             {dLvl, 8}, {dDec, 500}, {dSus, 0},
             {kL2Rate, 5.2}, {kL2Shape, "Sine"}},
            {M{"LFO 2", "Amp", 35}});

    program("BELL Marimba", {{kOut, 1}, {kAlgo, "Tower"}, {kTrans, -12}, {kCut, 9000},
             {aAtk, 0.5}, {aDec, 1100}, {aSus, 0}, {aRel, 400}, {aVel, 50},
             {bRatio, "x4"}, {bLvl, 22}, {bAtk, 0.5}, {bDec, 220}, {bSus, 0}, {bRel, 150}, {bVel, 60},
             {cLvl, 20}, {cAtk, 0.5}, {cDec, 150}, {cSus, 0}, {cVel, 60},
             {dRatio, "x3"}, {dLvl, 15}, {dAtk, 0.5}, {dDec, 60}, {dSus, 0}});

    program("BELL Xylophone", {{kAlgo, "Twins"}, {kTrans, 12}, {kCut, 16000},
             {aAtk, 0.5}, {aDec, 600}, {aSus, 0}, {aRel, 250}, {aVel, 50},
             {bRatio, "x3"}, {bLvl, 30}, {bAtk, 0.5}, {bDec, 80}, {bSus, 0}, {bVel, 70},
             {cRatio, "x3"}, {cLvl, 30}, {cAtk, 0.5}, {cDec, 250}, {cSus, 0}, {cRel, 150}, {cVel, 50},
             {dRatio, "x7"}, {dLvl, 15}, {dAtk, 0.5}, {dDec, 40}, {dSus, 0}});

    program("BELL Kalimba", {{kAlgo, "Twins"}, {kSpread, 25}, {kCut, 12000},
             {aAtk, 0.5}, {aDec, 1800}, {aSus, 0}, {aRel, 700}, {aVel, 50},
             {bRatio, "x3"}, {bLvl, 18}, {bAtk, 0.5}, {bDec, 120}, {bSus, 0}, {bVel, 70},
             {cRatio, "x5"}, {cFine, 40}, {cLvl, 18}, {cAtk, 0.5}, {cDec, 300}, {cSus, 0}, {cRel, 200}, {cVel, 50},
             {dRatio, "x2"}, {dLvl, 20}, {dAtk, 0.5}, {dDec, 80}, {dSus, 0},
             {kMatk, 0.5}, {kMdec, 60}},
            {M{"Mod Env", "Pitch", 1}});

    program("BELL Music Box", {{kAlgo, "Twins"}, {kTrans, 12}, {kSpread, 30}, {kCut, 18000},
             {aAtk, 0.5}, {aDec, 2200}, {aSus, 0}, {aRel, 2000}, {aVel, 30},
             {bRatio, "x5"}, {bLvl, 12}, {bAtk, 0.5}, {bDec, 200}, {bSus, 0}, {bVel, 50},
             {cRatio, "x6"}, {cLvl, 12}, {cAtk, 0.5}, {cDec, 400}, {cSus, 0}, {cRel, 400},
             {dLvl, 10}, {dDec, 300}, {dSus, 0}});

    program("BELL Glockenspiel", {{kAlgo, "Twins"}, {kTrans, 24}, {kCut, 18000},
             {aAtk, 0.5}, {aDec, 2500}, {aSus, 0}, {aRel, 1500}, {aVel, 50},
             {bRatio, "x3.5"}, {bLvl, 18}, {bAtk, 0.5}, {bDec, 400}, {bSus, 0}, {bVel, 70}, {bKey, -30},
             {cRatio, "x4"}, {cFine, -20}, {cLvl, 15}, {cAtk, 0.5}, {cDec, 900}, {cSus, 0}, {cRel, 900},
             {dLvl, 6}, {dDec, 300}, {dSus, 0}});

    program("BELL Gamelan", {{kOut, 2.5}, {kAlgo, "Crown"}, {kSpread, 35},
             {aLvl, 60}, {aAtk, 0.5}, {aDec, 6000}, {aSus, 0}, {aRel, 3000}, {aVel, 40},
             {bRatio, "x2"}, {bFine, -35}, {bLvl, 40}, {bAtk, 0.5}, {bDec, 4500}, {bSus, 0}, {bRel, 3000}, {bVel, 40},
             {cRatio, "x3.5"}, {cFine, 70}, {cLvl, 30}, {cAtk, 0.5}, {cDec, 3000}, {cSus, 0}, {cRel, 2500}, {cVel, 40},
             {dRatio, "x1.5"}, {dFine, 33}, {dLvl, 25}, {dAtk, 0.5}, {dDec, 1500}, {dSus, 0}, {dVel, 60}});

    program("BELL Steel Pan", {{kAlgo, "Fork"}, {kSpread, 20}, {kCut, 6000}, {kFtype, "LP 12"},
             {aAtk, 0.5}, {aDec, 1600}, {aSus, 0}, {aRel, 500}, {aVel, 55},
             {bRatio, "x2"}, {bLvl, 28}, {bAtk, 0.5}, {bDec, 600}, {bSus, 5}, {bVel, 70},
             {cRatio, "x3"}, {cLvl, 15}, {cAtk, 0.5}, {cDec, 300}, {cSus, 0},
             {dLvl, 25}, {dAtk, 0.5}, {dDec, 200}, {dSus, 0}});

    program("BELL Singing Bowl", {{kAlgo, "Organ"}, {kSpread, 20},
             {aLvl, 60}, {aAtk, 25}, {aDec, 10000}, {aSus, 0}, {aRel, 8000},
             {bFine, 5}, {bLvl, 50}, {bAtk, 25}, {bDec, 10000}, {bSus, 0}, {bRel, 8000}, {bPan, 25},
             {cRatio, "x2.5"}, {cFine, 140}, {cLvl, 30}, {cAtk, 25}, {cDec, 7000}, {cSus, 0}, {cRel, 6000}, {cPan, -25},
             {dRatio, "x5"}, {dFine, 70}, {dLvl, 15}, {dAtk, 25}, {dDec, 4000}, {dSus, 0}, {dRel, 4000},
             {kL2Rate, 0.4}, {kL2Shape, "Sine"}},
            {M{"LFO 2", "Level C", 15}});

    program("BELL Crystal Chime", {{kAlgo, "Twins"}, {kSpread, 40},
             {aAtk, 40}, {aDec, 5000}, {aSus, 0}, {aRel, 4000}, {aVel, 30},
             {bRatio, "x3.5"}, {bLvl, 30}, {bAtk, 20}, {bDec, 3000}, {bSus, 10}, {bVel, 50},
             {cRatio, "x4"}, {cFine, 6}, {cLvl, 30}, {cAtk, 60}, {cDec, 4000}, {cSus, 0}, {cRel, 4000},
             {dRatio, "x7"}, {dLvl, 15}, {dDec, 2000}, {dSus, 0},
             {kL2Rate, 0.3}},
            {M{"LFO 2", "Index", 25}});

    program("BELL Ring Bell", {{kOut, 2}, {kAlgo, "Twins"}, {kSpread, 25},
             {aLvl, 80}, {aMode, "Ring"}, {aAtk, 0.5}, {aDec, 4000}, {aSus, 0}, {aRel, 2500}, {aVel, 40},
             {bRatio, "x2.5"}, {bLvl, 100}, {bAtk, 0.5}, {bDec, 5000}, {bSus, 0}, {bRel, 2500},
             {cLvl, 55}, {cAtk, 0.5}, {cDec, 3500}, {cSus, 0}, {cRel, 2000}, {cVel, 40},
             {dRatio, "x3.5"}, {dLvl, 20}, {dAtk, 0.5}, {dDec, 800}, {dSus, 0}});

    program("BELL Handbells", {{kAlgo, "Twins"}, {kSpread, 30},
             {aAtk, 0.5}, {aDec, 4500}, {aSus, 0}, {aRel, 2500}, {aVel, 45},
             {bRatio, "x3"}, {bLvl, 20}, {bAtk, 0.5}, {bDec, 1500}, {bSus, 0}, {bVel, 60},
             {cRatio, "x3"}, {cLvl, 25}, {cAtk, 0.5}, {cDec, 2500}, {cSus, 0}, {cRel, 2000}, {cVel, 45},
             {dLvl, 12}, {dAtk, 0.5}, {dDec, 600}, {dSus, 0}});

    // Plucked strings and synth plucks.

    program("PLUCK Nylon Guitar", {{kAlgo, "Fork"}, {kSpread, 15}, {kCut, 5000},
             {aAtk, 1}, {aDec, 3500}, {aSus, 0}, {aRel, 300}, {aVel, 60},
             {bLvl, 28}, {bAtk, 0.5}, {bDec, 700}, {bSus, 0}, {bVel, 70}, {bKey, -20},
             {cRatio, "x3"}, {cLvl, 12}, {cAtk, 0.5}, {cDec, 300}, {cSus, 0},
             {dLvl, 15}, {dAtk, 0.5}, {dDec, 200}, {dSus, 0}});

    program("PLUCK Steel String", {{kOut, 2.5}, {kAlgo, "Fork"}, {kSpread, 30}, {kCut, 11000},
             {aAtk, 0.5}, {aDec, 4500}, {aSus, 0}, {aRel, 400}, {aVel, 55},
             {bLvl, 40}, {bAtk, 0.5}, {bDec, 1200}, {bSus, 0}, {bVel, 70}, {bKey, -25},
             {cRatio, "x2"}, {cLvl, 18}, {cAtk, 0.5}, {cDec, 600}, {cSus, 0},
             {dRatio, "x5"}, {dLvl, 10}, {dAtk, 0.5}, {dDec, 150}, {dSus, 0}});

    program("PLUCK Harp", {{kAlgo, "Twins"}, {kSpread, 25}, {kCut, 9000},
             {aAtk, 1}, {aDec, 4000}, {aSus, 0}, {aRel, 3000}, {aVel, 55},
             {bLvl, 12}, {bAtk, 0.5}, {bDec, 500}, {bSus, 0}, {bVel, 70},
             {cRatio, "x2"}, {cLvl, 25}, {cAtk, 1}, {cDec, 2500}, {cSus, 0}, {cRel, 2500}, {cVel, 50},
             {dLvl, 8}, {dAtk, 0.5}, {dDec, 300}, {dSus, 0}});

    program("PLUCK Koto", {{kAlgo, "Twins"}, {kCut, 10000},
             {aAtk, 0.5}, {aDec, 2500}, {aSus, 0}, {aRel, 400}, {aVel, 55},
             {bRatio, "x3"}, {bLvl, 30}, {bAtk, 0.5}, {bDec, 350}, {bSus, 0}, {bVel, 75}, {bKey, -20},
             {cRatio, "x2"}, {cLvl, 20}, {cAtk, 0.5}, {cDec, 800}, {cSus, 0}, {cRel, 300},
             {dRatio, "x4"}, {dLvl, 15}, {dAtk, 0.5}, {dDec, 200}, {dSus, 0},
             {kMatk, 0.5}, {kMdec, 150}},
            {M{"Mod Env", "Pitch", 2}});

    program("PLUCK Pizzicato", {{kOut, 2.5}, {kSpread, 40}, {kCut, 3500}, {kRes, 5},
             {aAtk, 1}, {aDec, 700}, {aSus, 0}, {aRel, 250}, {aVel, 60},
             {bLvl, 20}, {bAtk, 0.5}, {bDec, 250}, {bSus, 0}, {bVel, 60}});

    program("PLUCK Sitar Buzz", {{kSpread, 20}, {kCut, 8000},
             {aMode, "Fold"}, {aAtk, 0.5}, {aDec, 4000}, {aSus, 10}, {aRel, 500}, {aVel, 40},
             {bLvl, 35}, {bAtk, 0.5}, {bDec, 2500}, {bSus, 15}, {bVel, 50},
             {cRatio, "x3"}, {cLvl, 15}, {cAtk, 0.5}, {cDec, 1500}, {cSus, 10},
             {kMatk, 0.5}, {kMdec, 300}},
            {M{"Mod Env", "Pitch", 1}});

    program("PLUCK Banjo Twang", {{kOut, 2}, {kAlgo, "Fork"}, {kCut, 200}, {kFtype, "HP"},
             {aAtk, 0.5}, {aDec, 1200}, {aSus, 0}, {aRel, 120}, {aVel, 60},
             {bLvl, 45}, {bAtk, 0.5}, {bDec, 250}, {bSus, 0}, {bVel, 70},
             {cRatio, "x3"}, {cLvl, 20}, {cAtk, 0.5}, {cDec, 150}, {cSus, 0},
             {dLvl, 20}, {dAtk, 0.5}, {dDec, 100}, {dSus, 0}});

    program("PLUCK Neon Pluck", {{kSpread, 45}, {kCut, 1200}, {kRes, 30}, {kFenv, 55},
             {aWave, "Saw"}, {aAtk, 0.5}, {aDec, 1500}, {aSus, 20}, {aRel, 300}, {aVel, 40},
             {bLvl, 40}, {bAtk, 0.5}, {bDec, 300}, {bSus, 0}, {bVel, 60},
             {kMatk, 0.5}, {kMdec, 280}, {kMrel, 200}});

    program("PLUCK Tight Arp", {{kOut, 1}, {kAlgo, "Twins"}, {kSpread, 30}, {kCut, 8000},
             {aAtk, 0.5}, {aDec, 350}, {aSus, 0}, {aRel, 120}, {aVel, 50},
             {bRatio, "x2"}, {bLvl, 30}, {bAtk, 0.5}, {bDec, 120}, {bSus, 0}, {bVel, 60},
             {cRatio, "x2"}, {cLvl, 30}, {cAtk, 0.5}, {cDec, 250}, {cSus, 0}, {cRel, 120}, {cVel, 50},
             {dLvl, 25}, {dAtk, 0.5}, {dDec, 100}, {dSus, 0}});

    program("PLUCK Glass Pluck", {{kAlgo, "Twins"}, {kSpread, 35}, {kCut, 16000},
             {aAtk, 0.5}, {aDec, 1200}, {aSus, 0}, {aRel, 500}, {aVel, 50},
             {bRatio, "x3.5"}, {bLvl, 25}, {bAtk, 0.5}, {bDec, 200}, {bSus, 0}, {bVel, 70},
             {cFine, 8}, {cLvl, 40}, {cAtk, 0.5}, {cDec, 900}, {cSus, 0}, {cRel, 500}, {cVel, 50},
             {dRatio, "x7"}, {dLvl, 15}, {dAtk, 0.5}, {dDec, 150}, {dSus, 0}});

    program("PLUCK Dulcimer", {{kOut, -2}, {kAlgo, "Twins"}, {kSpread, 20}, {kCut, 10000},
             {aAtk, 0.5}, {aDec, 3000}, {aSus, 0}, {aRel, 800}, {aVel, 50},
             {bRatio, "x3"}, {bLvl, 25}, {bAtk, 0.5}, {bDec, 400}, {bSus, 0}, {bVel, 70},
             {cFine, 8}, {cLvl, 70}, {cAtk, 0.5}, {cDec, 3000}, {cSus, 0}, {cRel, 800}, {cVel, 50},
             {dRatio, "x2"}, {dLvl, 20}, {dAtk, 0.5}, {dDec, 300}, {dSus, 0}});

    program("PLUCK Harmonics", {{kOut, 1}, {kAlgo, "Trio"}, {kSpread, 20}, {kCut, 12000},
             {aRatio, "x2"}, {aLvl, 60}, {aAtk, 1}, {aDec, 3500}, {aSus, 0}, {aRel, 1500}, {aVel, 40},
             {bRatio, "x4"}, {bLvl, 25}, {bAtk, 1}, {bDec, 2500}, {bSus, 0}, {bRel, 1200}, {bVel, 40},
             {cRatio, "x2"}, {cLvl, 20}, {cAtk, 1}, {cDec, 1000}, {cSus, 0}, {cRel, 800},
             {dLvl, 10}, {dDec, 400}, {dSus, 0}});

    program("PLUCK Muted Pick", {{kOut, 3}, {kAlgo, "Fork"}, {kCut, 1800}, {kRes, 10},
             {aAtk, 0.5}, {aDec, 300}, {aSus, 0}, {aRel, 60}, {aVel, 60},
             {bLvl, 30}, {bAtk, 0.5}, {bDec, 100}, {bSus, 0}, {bVel, 60},
             {cRatio, "x2"}, {cLvl, 15}, {cAtk, 0.5}, {cDec, 80}, {cSus, 0},
             {dLvl, 10}, {dAtk, 0.5}, {dDec, 60}, {dSus, 0}});

    // Basses, most of them monophonic and an octave down.

    program("BASS Rubber Bass", {{kOut, 7}, {kAlgo, "Fork"}, {kFb, 45}, {kCut, 2200}, {kRes, 25}, {kFenv, 35},
             {kVmode, "Mono"}, {kGlide, 30}, {kTrans, -12},
             {aAtk, 1}, {aDec, 1200}, {aSus, 70}, {aRel, 120}, {aVel, 30},
             {bLvl, 70}, {bAtk, 1}, {bDec, 280}, {bSus, 25}, {bRel, 120}, {bVel, 80},
             {cRatio, "x2"}, {cLvl, 30}, {cAtk, 1}, {cDec, 400}, {cSus, 20}, {cRel, 120}, {cVel, 60},
             {dLvl, 40}, {dWave, "Saw"}, {dAtk, 1}, {dDec, 300}, {dSus, 30}, {dRel, 120}, {dVel, 60},
             {kMatk, 1}, {kMdec, 220}, {kMrel, 150}});

    program("BASS Slap Pop", {{kOut, 4}, {kAlgo, "Fork"}, {kFb, 50}, {kCut, 9000}, {kVmode, "Mono"}, {kTrans, -12},
             {aAtk, 0.5}, {aDec, 1200}, {aSus, 40}, {aRel, 100}, {aVel, 50},
             {bLvl, 55}, {bAtk, 0.5}, {bDec, 180}, {bSus, 5}, {bRel, 100}, {bVel, 90},
             {cRatio, "x3"}, {cLvl, 25}, {cAtk, 0.5}, {cDec, 100}, {cSus, 0}, {cVel, 80},
             {dLvl, 25}, {dAtk, 0.5}, {dDec, 150}, {dSus, 0}});

    program("BASS Solid FM", {{kOut, 4}, {kFb, 40}, {kCut, 5000}, {kVmode, "Mono"}, {kTrans, -12},
             {aAtk, 1}, {aDec, 1500}, {aSus, 70}, {aRel, 120}, {aVel, 30},
             {bLvl, 40}, {bAtk, 1}, {bDec, 600}, {bSus, 35}, {bRel, 120}, {bVel, 60},
             {cRatio, "x2"}, {cLvl, 15}, {cAtk, 1}, {cDec, 400}, {cSus, 20}, {cRel, 120},
             {dLvl, 20}, {dAtk, 1}, {dDec, 300}, {dSus, 10}, {dRel, 120}});

    program("BASS Sub Sine", {{kOut, 3}, {kCut, 1200}, {kVmode, "Mono"}, {kGlide, 40}, {kTrans, -12},
             {aAtk, 3}, {aRel, 150},
             {bLvl, 8}});

    program("BASS Fingered", {{kOut, 5.5}, {kAlgo, "Twins"}, {kCut, 4000}, {kVmode, "Mono"}, {kTrans, -12},
             {aDec, 2500}, {aSus, 30}, {aRel, 120}, {aVel, 50},
             {bLvl, 30}, {bAtk, 1}, {bDec, 700}, {bSus, 15}, {bRel, 120}, {bVel, 70},
             {cRatio, "x2"}, {cLvl, 15}, {cAtk, 1}, {cDec, 400}, {cSus, 10}, {cRel, 120}, {cVel, 50},
             {dLvl, 15}, {dAtk, 1}, {dDec, 300}, {dSus, 0}});

    program("BASS Upright Wood", {{kCut, 1800}, {kRes, 10}, {kTrans, -12},
             {aAtk, 3}, {aDec, 2000}, {aSus, 10}, {aRel, 200}, {aVel, 55},
             {bLvl, 18}, {bAtk, 1}, {bDec, 400}, {bSus, 5}, {bVel, 60},
             {cRatio, "x2"}, {cLvl, 10}, {cAtk, 0.5}, {cDec, 200}, {cSus, 0},
             {kMatk, 0.5}, {kMdec, 80}},
            {M{"Mod Env", "Pitch", 2}});

    program("BASS Saw Sweep", {{kOut, 3.5}, {kAlgo, "Twins"}, {kCut, 400}, {kRes, 35}, {kFenv, 55}, {kVmode, "Mono"},
             {kGlide, 25},
             {kTrans, -12},
             {aLvl, 80}, {aWave, "Saw"}, {aAtk, 1}, {aSus, 80}, {aRel, 100},
             {cRatio, "x0.5"}, {cLvl, 45}, {cWave, "Square"}, {cRel, 100},
             {kMatk, 0.5}, {kMdec, 500}, {kMsus, 20}, {kMrel, 200}});

    program("BASS Acid Line", {{kCut, 350}, {kRes, 62}, {kFenv, 65}, {kVmode, "Legato"}, {kGlide, 70}, {kTrans, -12},
             {aWave, "Square"}, {aAtk, 1}, {aRel, 80},
             {kMatk, 0.5}, {kMdec, 350}, {kMrel, 120}},
            {M{"Velocity", "Cutoff", 25}});

    program("BASS Detune Growl", {{kOut, 0.5}, {kAlgo, "Crown"}, {kCut, 900}, {kRes, 20}, {kVmode, "Mono"},
             {kTrans, -12},
             {aLvl, 60}, {aWave, "Saw"}, {aRel, 120},
             {bFine, 14}, {bLvl, 60}, {bWave, "Saw"}, {bRel, 120},
             {cRatio, "x0.5"}, {cFine, -7}, {cLvl, 40}, {cWave, "Saw"}, {cRel, 120},
             {dLvl, 8},
             {kL2Rate, 0.25}},
            {M{"LFO 2", "Cutoff", 20}});

    program("BASS Wobble FM", {{kOut, 1}, {kCut, 1500}, {kRes, 25}, {kVmode, "Mono"}, {kTrans, -12},
             {aAtk, 1}, {aRel, 100},
             {bLvl, 35},
             {cRatio, "x2"}, {cLvl, 10},
             {kL1Sync, "On"}},
            {M{"LFO 1", "Index", 70}, M{"LFO 1", "Cutoff", 30}});

    program("BASS Fold Growl", {{kOut, 3}, {kAlgo, "Twins"}, {kCut, 3000}, {kRes, 15}, {kVmode, "Mono"}, {kGlide, 20},
             {kTrans, -12},
             {aMode, "Fold"}, {aAtk, 1}, {aDec, 800}, {aSus, 60}, {aRel, 100}, {aVel, 40},
             {bLvl, 45}, {bAtk, 1}, {bDec, 600}, {bSus, 40}, {bVel, 70},
             {cRatio, "x0.5"}, {cLvl, 50}, {cRel, 100}},
            {M{"Wheel", "Index", 60}, M{"Pressure", "Level B", 30}});

    program("BASS Picked", {{kOut, 5}, {kAlgo, "Fork"}, {kCut, 6000}, {kVmode, "Mono"}, {kTrans, -12},
             {aAtk, 0.5}, {aDec, 1800}, {aSus, 35}, {aRel, 90}, {aVel, 45},
             {bLvl, 38}, {bAtk, 0.5}, {bDec, 350}, {bSus, 15}, {bVel, 75},
             {cLvl, 20}, {cAtk, 0.5}, {cDec, 60}, {cSus, 0},
             {dRatio, "x5"}, {dLvl, 15}, {dAtk, 0.5}, {dDec, 40}, {dSus, 0}});

    program("BASS Pluck Punch", {{kOut, 2}, {kCut, 3000}, {kTrans, -12},
             {aAtk, 0.5}, {aDec, 450}, {aSus, 0}, {aRel, 80}, {aVel, 50},
             {bLvl, 50}, {bAtk, 0.5}, {bDec, 120}, {bSus, 0}, {bVel, 70},
             {cRatio, "x2"}, {cLvl, 15}, {cAtk, 0.5}, {cDec, 60}, {cSus, 0}});

    program("BASS Sub Boom", {{kOut, 3.5}, {kCut, 2000}, {kVmode, "Mono"}, {kTrans, -12},
             {aAtk, 0.5}, {aDec, 1500}, {aSus, 0}, {aRel, 300},
             {bLvl, 10}, {bAtk, 0.5}, {bDec, 80}, {bSus, 0},
             {kMatk, 0.5}, {kMdec, 90}},
            {M{"Mod Env", "Pitch", 30}});

    program("BASS Ring Mod", {{kOut, 4.5}, {kAlgo, "Twins"}, {kCut, 2500}, {kRes, 20}, {kVmode, "Mono"}, {kTrans, -12},
             {aLvl, 90}, {aMode, "Ring"}, {aAtk, 1}, {aDec, 1500}, {aSus, 60}, {aRel, 120},
             {bRatio, "x2"}, {bLvl, 100}, {bRel, 120},
             {cLvl, 50}, {cRel, 120},
             {kL2Rate, 0.2}},
            {M{"LFO 2", "Level B", 20}});

    program("BASS Hollow Square", {{kAlgo, "Trio"}, {kCut, 1400}, {kRes, 15}, {kFenv, 25}, {kTrans, -12},
             {aLvl, 70}, {aWave, "Square"}, {aAtk, 1}, {aRel, 120},
             {bRatio, "x0.5"}, {bLvl, 55}, {bAtk, 1}, {bRel, 120},
             {kMatk, 0.5}, {kMdec, 400}});

    program("BASS Fretless", {{kOut, 3}, {kCut, 1500}, {kFenv, 30}, {kVmode, "Legato"}, {kGlide, 90}, {kTrans, -12},
             {aAtk, 15}, {aRel, 150},
             {bLvl, 22}, {bAtk, 10}, {bDec, 1200}, {bSus, 30},
             {kL1Rate, 5}, {kMatk, 60}, {kMdec, 500}, {kMsus, 20}},
            {M{"LFO 1", "Pitch", 1}});

    program("BASS Glass Bass", {{kOut, 4}, {kAlgo, "Twins"}, {kCut, 8000}, {kVmode, "Mono"}, {kTrans, -12},
             {aAtk, 1}, {aDec, 2000}, {aSus, 60}, {aRel, 150}, {aVel, 40},
             {bLvl, 35}, {bAtk, 1}, {bDec, 500}, {bSus, 20}, {bVel, 60},
             {cRatio, "x2"}, {cLvl, 30}, {cAtk, 0.5}, {cDec, 700}, {cSus, 0}, {cRel, 150},
             {dRatio, "x3.5"}, {dLvl, 30}, {dAtk, 0.5}, {dDec, 300}, {dSus, 0}});

    // Leads and solo winds.

    program("LEAD Solar Lead", {{kOut, 4}, {kFb, 50}, {kCut, 6000}, {kRes, 30}, {kFenv, 20}, {kVmode, "Legato"},
             {kGlide, 60},
             {aWave, "Saw"}, {aAtk, 3}, {aDec, 2000}, {aSus, 80}, {aRel, 250}, {aVel, 30},
             {bLvl, 45}, {bAtk, 3}, {bDec, 1500}, {bSus, 60}, {bRel, 250}, {bVel, 50},
             {cRatio, "x2"}, {cLvl, 25}, {cAtk, 3}, {cDec, 800}, {cSus, 40}, {cRel, 250}, {cVel, 50},
             {dLvl, 30}, {dAtk, 3}, {dDec, 800}, {dSus, 40}, {dRel, 250}, {dVel, 50},
             {kL1Rate, 5.5}, {kMatk, 10}, {kMdec, 900}, {kMsus, 30}, {kMrel, 300}},
            {M{"Wheel", "Index", 60}, M{"LFO 1", "Pitch", 1}, M{"Pressure", "Cutoff", 30}});

    program("LEAD Sync Sweep", {{kOut, 1}, {kIndex, 50}, {kVmode, "Legato"}, {kGlide, 40},
             {bRatio, "x2"}, {bLvl, 40},
             {cRatio, "x3"}, {cLvl, 20},
             {kMatk, 0.5}, {kMsus, 20}, {kMrel, 200}},
            {M{"Mod Env", "Index", 70}, M{"Wheel", "Index", 40}});

    program("LEAD Chip Square", {{kOut, 2}, {kVmode, "Mono"},
             {aLvl, 70}, {aWave, "Square"}, {aAtk, 1}, {aRel, 50},
             {kL1Rate, 6}},
            {M{"LFO 1", "Pitch", 1.5}});

    program("LEAD Breathy Flute", {{kOut, 3}, {kAlgo, "Trio"}, {kCut, 6000}, {kVmode, "Legato"}, {kGlide, 30},
             {aAtk, 60}, {aSus, 85}, {aRel, 180}, {aVel, 30},
             {bRatio, "x8"}, {bLvl, 10}, {bWave, "Noise"}, {bAtk, 30}, {bDec, 300}, {bSus, 40}, {bRel, 180},
             {cRatio, "x2"}, {cLvl, 10}, {cAtk, 60}, {cRel, 180},
             {dLvl, 10},
             {kL1Rate, 5}},
            {M{"LFO 1", "Pitch", 1}, M{"LFO 1", "Amp", 8}});

    program("LEAD Pan Pipe", {{kAlgo, "Trio"}, {kCut, 5000},
             {aAtk, 30}, {aDec, 400}, {aSus, 70}, {aRel, 150}, {aVel, 30},
             {bRatio, "x4"}, {bLvl, 18}, {bWave, "Noise"}, {bAtk, 5}, {bDec, 150}, {bSus, 5}, {bRel, 150},
             {cRatio, "x3"}, {cLvl, 8}, {cAtk, 30}, {cRel, 150},
             {kL1Rate, 4.5}},
            {M{"LFO 1", "Pitch", 0.7}});

    program("LEAD Clarinet", {{kOut, 2}, {kCut, 4500}, {kVmode, "Legato"}, {kGlide, 20},
             {aAtk, 35}, {aSus, 90}, {aRel, 120}, {aVel, 30},
             {bRatio, "x2"}, {bLvl, 32}, {bAtk, 50}, {bDec, 800}, {bSus, 80}, {bVel, 50},
             {kL1Rate, 5}},
            {M{"LFO 1", "Pitch", 0.5}});

    program("LEAD Oboe", {{kAlgo, "Pair"}, {kCut, 3500}, {kRes, 20}, {kFtype, "LP 12"}, {kVmode, "Legato"},
             {kGlide, 20},
             {aAtk, 40}, {aSus, 90}, {aRel, 120},
             {bLvl, 40}, {bAtk, 40}, {bSus, 85},
             {cRatio, "x4"}, {cLvl, 15}, {cAtk, 40},
             {kL1Rate, 5.5}},
            {M{"LFO 1", "Pitch", 0.8}});

    program("LEAD Whistler", {{kOut, 2}, {kAlgo, "Trio"}, {kVmode, "Legato"}, {kGlide, 50}, {kTrans, 12},
             {aAtk, 25}, {aRel, 120},
             {bRatio, "x16"}, {bLvl, 4}, {bWave, "Noise"}, {bAtk, 25}, {bRel, 120},
             {kL1Rate, 5.5}},
            {M{"LFO 1", "Pitch", 1.2}});

    program("LEAD Ether Sine", {{kOut, 2}, {kAlgo, "Trio"}, {kVmode, "Legato"}, {kGlide, 220},
             {aAtk, 80}, {aRel, 400},
             {cRatio, "x2"}, {cLvl, 15}, {cAtk, 80}, {cRel, 400},
             {kL1Rate, 4.8}},
            {M{"LFO 1", "Pitch", 3}});

    program("LEAD Fold Scream", {{kOut, 2}, {kAlgo, "Twins"}, {kCut, 7000}, {kRes, 25}, {kFenv, 20}, {kVmode, "Legato"},
             {kGlide, 40},
             {aMode, "Fold"}, {aRel, 150},
             {bLvl, 70}, {bRel, 150},
             {cFine, 7}, {cLvl, 40}, {cWave, "Saw"}, {cRel, 150},
             {dRatio, "x2"}, {dLvl, 20},
             {kL1Rate, 5.5}},
            {M{"Wheel", "Index", 50}, M{"Pressure", "Level B", 40}, M{"LFO 1", "Pitch", 1}});

    program("LEAD Bell Lead", {{kAlgo, "Twins"}, {kVmode, "Legato"}, {kGlide, 30},
             {aAtk, 1}, {aRel, 250},
             {bRatio, "x3.5"}, {bLvl, 25}, {bAtk, 0.5}, {bDec, 500}, {bSus, 10},
             {cLvl, 40}, {cWave, "Saw"}, {cAtk, 1}, {cRel, 250},
             {dLvl, 30}, {dSus, 60},
             {kL1Rate, 5}},
            {M{"LFO 1", "Pitch", 1}});

    program("LEAD Twin Saw", {{kOut, 0.5}, {kAlgo, "Crown"}, {kCut, 5000}, {kRes, 20}, {kFenv, 20}, {kVmode, "Mono"},
             {kGlide, 50},
             {aLvl, 70}, {aWave, "Saw"},
             {bFine, 10}, {bLvl, 70}, {bWave, "Saw"},
             {cRatio, "x2"}, {cFine, -6}, {cLvl, 25}, {cWave, "Saw"},
             {kL1Rate, 5.5}},
            {M{"LFO 1", "Pitch", 1}});

    program("LEAD Ring Lead", {{kOut, 5}, {kAlgo, "Twins"}, {kCut, 6000}, {kVmode, "Legato"}, {kGlide, 30},
             {aMode, "Ring"}, {aRel, 200},
             {bRatio, "x2"}, {bLvl, 90}, {bRel, 200},
             {cLvl, 40}, {cRel, 200},
             {dLvl, 20},
             {kL1Rate, 5}},
            {M{"LFO 1", "Pitch", 1}});

    program("LEAD Harmonica", {{kOut, 1.5}, {kAlgo, "Pair"}, {kCut, 3000}, {kRes, 15}, {kFtype, "LP 12"},
             {kVmode, "Legato"}, {kGlide, 15},
             {aAtk, 30}, {aSus, 85}, {aRel, 150},
             {bLvl, 40}, {bAtk, 30},
             {cRatio, "x2"}, {cLvl, 20},
             {dRatio, "x3"}, {dLvl, 10},
             {kL1Rate, 6}},
            {M{"Pressure", "Index", 40}, M{"LFO 1", "Amp", 10}});

    program("LEAD Fiddle", {{kOut, 0.5}, {kFb, 30}, {kCut, 4500}, {kRes, 10}, {kVmode, "Legato"}, {kGlide, 40},
             {aAtk, 80}, {aRel, 200},
             {bLvl, 45}, {bAtk, 60},
             {cRatio, "x3"}, {cLvl, 15}, {cAtk, 60},
             {dLvl, 10},
             {kL1Rate, 5.5}},
            {M{"LFO 1", "Pitch", 1.2}});

    // Brass and reeds.

    program("BRASS Brass Rise", {{kOut, 4}, {kFb, 35}, {kSpread, 35}, {kCut, 7000}, {kRes, 15}, {kFenv, 25},
             {aAtk, 40}, {aDec, 900}, {aSus, 85}, {aRel, 300}, {aVel, 40},
             {bLvl, 70}, {bAtk, 90}, {bDec, 1200}, {bSus, 60}, {bRel, 300}, {bVel, 60},
             {cLvl, 40}, {cAtk, 120}, {cDec, 1500}, {cSus, 50}, {cRel, 300}, {cVel, 50},
             {dLvl, 30}, {dAtk, 60}, {dDec, 1500}, {dSus, 40}, {dRel, 300}, {dVel, 50},
             {kL1Rate, 5.5}, {kMatk, 80}, {kMdec, 800}, {kMsus, 40}, {kMrel, 300}},
            {M{"Wheel", "Index", 40}, M{"Pressure", "Index", 30}, M{"Velocity", "Cutoff", 25}});

    program("BRASS Trumpet", {{kOut, 6}, {kCut, 5500}, {kRes, 10}, {kFenv, 15}, {kVmode, "Legato"}, {kGlide, 20},
             {aAtk, 25}, {aSus, 85}, {aRel, 150}, {aVel, 40},
             {bLvl, 50}, {bAtk, 50}, {bDec, 800}, {bSus, 75}, {bVel, 70},
             {cLvl, 15}, {cAtk, 80}, {cSus, 70},
             {kL1Rate, 5.5}, {kMatk, 0.5}, {kMdec, 120}},
            {M{"LFO 1", "Pitch", 0.8}, M{"Mod Env", "Pitch", -4}});

    program("BRASS Trombone", {{kOut, 7.5}, {kCut, 3000}, {kRes, 10}, {kVmode, "Legato"}, {kGlide, 60}, {kTrans, -12},
             {aAtk, 35}, {aSus, 90}, {aRel, 180}, {aVel, 40},
             {bLvl, 45}, {bAtk, 80}, {bDec, 900}, {bSus, 70}, {bVel, 60},
             {cLvl, 10}, {cAtk, 100},
             {kL1Rate, 5}},
            {M{"LFO 1", "Pitch", 0.6}});

    program("BRASS French Horn", {{kOut, 0.5}, {kSpread, 20}, {kCut, 1800}, {kRes, 5},
             {aAtk, 60}, {aSus, 90}, {aRel, 250}, {aVel, 40},
             {bLvl, 30}, {bAtk, 70}, {bDec, 1000}, {bSus, 60}, {bVel, 60},
             {cRatio, "x2"}, {cLvl, 8}});

    program("BRASS Section Stab", {{kOut, 1}, {kAlgo, "Crown"}, {kFb, 30}, {kSpread, 45}, {kCut, 7000}, {kFenv, 30},
             {aAtk, 8}, {aDec, 400}, {aSus, 40}, {aRel, 150}, {aVel, 40},
             {bFine, 8}, {bAtk, 8}, {bDec, 400}, {bSus, 40}, {bRel, 150}, {bVel, 40},
             {cRatio, "x0.5"}, {cLvl, 60}, {cAtk, 8}, {cDec, 400}, {cSus, 40}, {cRel, 150}, {cVel, 40},
             {dLvl, 45}, {dAtk, 15}, {dDec, 250}, {dSus, 30},
             {kMatk, 0.5}, {kMdec, 250}},
            {M{"Velocity", "Index", 30}});

    program("BRASS Synth Brass", {{kAlgo, "Trio"}, {kSpread, 40}, {kCut, 900}, {kRes, 20}, {kFenv, 55},
             {aLvl, 60}, {aWave, "Saw"}, {aAtk, 30}, {aRel, 300},
             {bFine, 9}, {bLvl, 60}, {bWave, "Saw"}, {bAtk, 30}, {bRel, 300},
             {cRatio, "x0.5"}, {cLvl, 30}, {cAtk, 30}, {cRel, 300},
             {kMatk, 80}, {kMdec, 700}, {kMsus, 40}, {kMrel, 300}});

    program("BRASS Tuba", {{kOut, 4.5}, {kCut, 1200}, {kVmode, "Legato"}, {kGlide, 30}, {kTrans, -12},
             {aAtk, 40}, {aRel, 150},
             {bLvl, 35}, {bAtk, 60}, {bSus, 70}});

    program("BRASS Tenor Sax", {{kOut, 1.5}, {kAlgo, "Fork"}, {kCut, 3500}, {kRes, 15}, {kFtype, "LP 12"},
             {kVmode, "Legato"}, {kGlide, 25},
             {aAtk, 30}, {aSus, 90}, {aRel, 150}, {aVel, 40},
             {bLvl, 40}, {bAtk, 30}, {bSus, 80}, {bVel, 60},
             {cRatio, "x3"}, {cLvl, 25}, {cAtk, 30},
             {dLvl, 8}, {dWave, "Noise"},
             {kL1Rate, 5}},
            {M{"Pressure", "Index", 40}, M{"LFO 1", "Pitch", 0.8}});

    program("BRASS Soprano Sax", {{kOut, 3}, {kAlgo, "Pair"}, {kCut, 5000}, {kVmode, "Legato"}, {kGlide, 20},
             {kTrans, 12},
             {aAtk, 25}, {aSus, 90}, {aRel, 120},
             {bLvl, 35}, {bAtk, 25},
             {cRatio, "x2"}, {cLvl, 15},
             {dRatio, "x3"}, {dLvl, 10},
             {kL1Rate, 5.5}},
            {M{"LFO 1", "Pitch", 1}});

    program("BRASS Wah Mute", {{kOut, 2}, {kCut, 900}, {kRes, 35}, {kFtype, "BP"}, {kFenv, 40},
             {aAtk, 20}, {aSus, 85}, {aRel, 150},
             {bLvl, 45}, {bAtk, 20}, {bSus, 80},
             {kMatk, 40}, {kMdec, 300}, {kMsus, 20}},
            {M{"Velocity", "Cutoff", 20}});

    program("BRASS Brass Swell", {{kAlgo, "Crown"}, {kSpread, 50}, {kCut, 6000},
             {aLvl, 60}, {aAtk, 400}, {aRel, 600},
             {bFine, 6}, {bLvl, 60}, {bAtk, 400}, {bRel, 600},
             {cRatio, "x2"}, {cFine, -4}, {cLvl, 35}, {cAtk, 400}, {cRel, 600},
             {dLvl, 35}, {dAtk, 900}, {dRel, 600},
             {kL2Rate, 0.2}},
            {M{"LFO 2", "Index", 15}});

    // Pads, strings and choirs.

    program("PAD Nebula Pad", {{kOut, 2}, {kAlgo, "Trio"}, {kFb, 30}, {kIndex, 60}, {kSpread, 70}, {kCut, 5000},
             {kRes, 15},
             {aLvl, 70}, {aWave, "Saw"}, {aAtk, 900}, {aDec, 3000}, {aSus, 80}, {aRel, 3000}, {aVel, 20}, {aPan, -40},
             {bRatio, "x2"}, {bFine, 3}, {bLvl, 50}, {bWave, "Tri"}, {bAtk, 1200}, {bDec, 3000}, {bSus, 80},
             {bRel, 3000}, {bVel, 20}, {bPan, 40},
             {cFine, -5}, {cLvl, 80}, {cAtk, 1500}, {cDec, 4000}, {cSus, 80}, {cRel, 3500}, {cVel, 20},
             {dRatio, "x3"}, {dLvl, 40}, {dAtk, 2000}, {dDec, 4000}, {dSus, 70}, {dRel, 3500}, {dVel, 20},
             {kL1Rate, 0.25}, {kL1Shape, "Drift"}, {kL2Rate, 0.08}},
            {M{"LFO 2", "Index", 50}, M{"LFO 1", "Pan", 25}});

    program("PAD Warm Crown", {{kAlgo, "Crown"}, {kSpread, 50}, {kCut, 3500},
             {aLvl, 60}, {aAtk, 600}, {aDec, 2000}, {aRel, 1800},
             {bFine, 7}, {bLvl, 60}, {bAtk, 600}, {bDec, 2000}, {bRel, 1800},
             {cFine, -7}, {cLvl, 60}, {cAtk, 600}, {cDec, 2000}, {cRel, 1800},
             {dLvl, 18},
             {kL2Rate, 0.15}},
            {M{"LFO 2", "Index", 20}});

    program("PAD Glass Pad", {{kAlgo, "Twins"}, {kSpread, 40}, {kCut, 12000},
             {aAtk, 500}, {aRel, 2500},
             {bRatio, "x3.5"}, {bLvl, 22}, {bAtk, 300}, {bSus, 60},
             {cRatio, "x2"}, {cFine, 5}, {cLvl, 40}, {cAtk, 500}, {cRel, 2500},
             {dRatio, "x7"}, {dLvl, 10},
             {kL2Rate, 0.12}},
            {M{"LFO 2", "Level B", 15}});

    program("PAD String Ensemble", {{kOut, 3}, {kAlgo, "Crown"}, {kSpread, 60}, {kCut, 3800}, {kRes, 5},
             {aLvl, 55}, {aWave, "Saw"}, {aAtk, 350}, {aDec, 2000}, {aRel, 900},
             {bFine, 9}, {bLvl, 55}, {bWave, "Saw"}, {bAtk, 350}, {bDec, 2000}, {bRel, 900},
             {cRatio, "x2"}, {cFine, -5}, {cLvl, 25}, {cWave, "Saw"}, {cAtk, 350}, {cDec, 2000}, {cRel, 900},
             {kL1Rate, 5.5}},
            {M{"LFO 1", "Pitch", 0.4}});

    program("PAD Air Choir", {{kOut, 1.5}, {kAlgo, "Organ"}, {kSpread, 50}, {kCut, 1800},
             {aLvl, 60}, {aAtk, 450}, {aRel, 1500},
             {bRatio, "x2"}, {bLvl, 25}, {bAtk, 450}, {bRel, 1500},
             {cRatio, "x3"}, {cLvl, 18}, {cAtk, 450}, {cRel, 1500},
             {dRatio, "x8"}, {dLvl, 5}, {dWave, "Noise"}, {dAtk, 450}, {dRel, 1500},
             {kL1Rate, 5}, {kL2Rate, 0.2}},
            {M{"LFO 1", "Pitch", 0.6}, M{"LFO 2", "Level B", 10}});

    program("PAD Breathing", {{kOut, -0.5}, {kSpread, 40}, {kCut, 6000},
             {aAtk, 800}, {aRel, 2500},
             {bLvl, 35}, {bAtk, 800},
             {cRatio, "x2"}, {cLvl, 10},
             {kL2Rate, 0.25}, {kL2Shape, "Sine"}},
            {M{"LFO 2", "Index", 60}, M{"LFO 2", "Amp", 15}});

    program("PAD Slow Sweep", {{kOut, 1}, {kAlgo, "Twins"}, {kSpread, 50}, {kCut, 300}, {kRes, 35}, {kFenv, 60},
             {aLvl, 60}, {aWave, "Saw"}, {aAtk, 200}, {aRel, 2500},
             {bRatio, "x2"}, {bLvl, 15},
             {cFine, 10}, {cLvl, 60}, {cWave, "Saw"}, {cAtk, 200}, {cRel, 2500},
             {kMatk, 4000}, {kMdec, 6000}, {kMsus, 50}, {kMrel, 3000}});

    program("PAD Dark Drone", {{kAlgo, "Tower"}, {kFb, 40}, {kSpread, 30}, {kCut, 1200}, {kRes, 25}, {kTrans, -12},
             {aRatio, "x0.5"}, {aLvl, 60}, {aAtk, 1500}, {aRel, 4000},
             {bLvl, 70}, {bAtk, 1500}, {bRel, 4000},
             {cRatio, "x1.5"}, {cLvl, 25},
             {dLvl, 15},
             {kL1Rate, 0.2}, {kL1Shape, "Drift"}, {kL2Rate, 0.07}},
            {M{"LFO 2", "Cutoff", 20}, M{"LFO 1", "Pitch", 0.3}});

    program("PAD Shimmer", {{kOut, 1.5}, {kAlgo, "Organ"}, {kSpread, 60}, {kCut, 18000},
             {aLvl, 60}, {aAtk, 800}, {aRel, 3000},
             {bRatio, "x2"}, {bFine, 4}, {bLvl, 35}, {bAtk, 800}, {bRel, 3000},
             {cRatio, "x4"}, {cFine, -3}, {cLvl, 20}, {cAtk, 800}, {cRel, 3000},
             {dRatio, "x8"}, {dLvl, 10}, {dAtk, 800}, {dRel, 3000},
             {kL2Rate, 0.3}, {kL2Shape, "Drift"}},
            {M{"LFO 2", "Level C", 20}});

    program("PAD Hollow", {{kAlgo, "Trio"}, {kSpread, 45}, {kCut, 2500}, {kRes, 15},
             {aLvl, 45}, {aWave, "Square"}, {aAtk, 500}, {aRel, 2000},
             {bRatio, "x2"}, {bFine, 5}, {bLvl, 25}, {bWave, "Square"}, {bAtk, 500}, {bRel, 2000},
             {cLvl, 40}, {cAtk, 500}, {cRel, 2000},
             {dRatio, "x3"}, {dLvl, 15},
             {kL1Rate, 0.4}},
            {M{"LFO 1", "Cutoff", 10}});

    program("PAD Bell Pad", {{kAlgo, "Twins"}, {kSpread, 40},
             {aAtk, 0.5}, {aDec, 3000}, {aSus, 0}, {aRel, 2000},
             {bRatio, "x3.5"}, {bLvl, 30}, {bAtk, 0.5}, {bDec, 1200}, {bSus, 0},
             {cFine, 5}, {cLvl, 70}, {cAtk, 600}, {cRel, 2500},
             {dLvl, 20}, {dAtk, 400}});

    program("PAD Analog Soft", {{kOut, 2}, {kAlgo, "Twins"}, {kSpread, 70}, {kCut, 1600}, {kRes, 10},
             {aLvl, 55}, {aWave, "Saw"}, {aAtk, 300}, {aRel, 1500},
             {cFine, 12}, {cLvl, 55}, {cWave, "Tri"}, {cAtk, 300}, {cRel, 1500},
             {kL1Rate, 0.3}, {kL1Shape, "Drift"}},
            {M{"LFO 1", "Pitch", 0.4}, M{"LFO 2", "Cutoff", 8}});

    program("PAD Data Stream", {{kSpread, 40}, {kCut, 8000}, {kRes, 20},
             {aAtk, 300}, {aRel, 1500},
             {bRatio, "x2"}, {bLvl, 30},
             {cRatio, "x3"}, {cLvl, 15},
             {kL1Sync, "On"}, {kL1Div, "1/16"}, {kL1Shape, "S&H"}, {kL2Rate, 0.4}},
            {M{"LFO 1", "Index", 45}, M{"LFO 2", "Pan", 50}, M{"LFO 1", "Cutoff", 15}});

    program("PAD Tidal", {{kAlgo, "Twins"}, {kSpread, 30},
             {aAtk, 1000}, {aRel, 3000},
             {bLvl, 30},
             {cRatio, "x2"}, {cFine, 4}, {cLvl, 40}, {cAtk, 1000}, {cRel, 3000},
             {dRatio, "x3"}, {dLvl, 15},
             {kL1Rate, 0.3}, {kL2Rate, 0.1}},
            {M{"LFO 2", "Level B", 25}, M{"LFO 2", "Pan", 40}, M{"LFO 1", "Level D", 20}});

    program("PAD Wind Pad", {{kOut, 2}, {kAlgo, "Trio"}, {kCut, 1500}, {kRes, 30},
             {aLvl, 40}, {aAtk, 1200}, {aRel, 3000},
             {bRatio, "x16"}, {bLvl, 35}, {bWave, "Noise"}, {bAtk, 1200}, {bRel, 3000},
             {cRatio, "x2"}, {cLvl, 20}, {cAtk, 1200}, {cRel, 3000},
             {kL2Rate, 0.15}},
            {M{"LFO 2", "Cutoff", 30}});

    program("PAD Fifths", {{kAlgo, "Organ"}, {kSpread, 50}, {kCut, 5000},
             {aLvl, 55}, {aAtk, 400}, {aRel, 2000},
             {bRatio, "x1.5"}, {bLvl, 45}, {bAtk, 400}, {bRel, 2000},
             {cRatio, "x2"}, {cLvl, 30}, {cAtk, 400}, {cRel, 2000},
             {dRatio, "x3"}, {dLvl, 20}, {dAtk, 400}, {dRel, 2000},
             {kL1Rate, 5}},
            {M{"LFO 1", "Pitch", 0.3}});

    // Drums and percussion.

    program("PERC Static Kit", {{kAlgo, "Trio"}, {kCut, 14000}, {kRes, 10}, {kFtype, "LP 12"},
             {aRatio, "x16"}, {aLvl, 50}, {aWave, "Noise"}, {aAtk, 0.5}, {aDec, 160}, {aSus, 0}, {aRel, 120},
             {aVel, 60},
             {bRatio, "x0.5"}, {bLvl, 90}, {bAtk, 0.5}, {bDec, 220}, {bSus, 0}, {bRel, 150}, {bVel, 50},
             {cLvl, 60}, {cAtk, 0.5}, {cDec, 140}, {cSus, 0}, {cRel, 100}, {cVel, 70},
             {dRatio, "x2"}, {dLvl, 50}, {dWave, "Noise"}, {dAtk, 0.5}, {dDec, 120}, {dSus, 0}, {dRel, 100}, {dVel, 70},
             {kMatk, 0.5}, {kMdec, 60}, {kMrel, 60}},
            {M{"Mod Env", "Pitch", 25}});

    program("PERC FM Kick", {{kOut, 4}, {kTrans, -12},
             {aAtk, 0.5}, {aDec, 450}, {aSus, 0}, {aRel, 300}, {aVel, 40},
             {bLvl, 15}, {bAtk, 0.5}, {bDec, 25}, {bSus, 0},
             {kMatk, 0.5}, {kMdec, 70}, {kMrel, 50}},
            {M{"Mod Env", "Pitch", 75}});

    program("PERC FM Snare", {{kOut, 4}, {kAlgo, "Trio"}, {kCut, 9000}, {kFtype, "LP 12"},
             {aLvl, 70}, {aAtk, 0.5}, {aDec, 180}, {aSus, 0}, {aRel, 150}, {aVel, 50},
             {bRatio, "x16"}, {bLvl, 60}, {bWave, "Noise"}, {bAtk, 0.5}, {bDec, 220}, {bSus, 0}, {bRel, 180},
             {bVel, 50},
             {cRatio, "x1.5"}, {cLvl, 30}, {cAtk, 0.5}, {cDec, 120}, {cSus, 0}, {cRel, 100},
             {dRatio, "x2.5"}, {dLvl, 30}, {dAtk, 0.5}, {dDec, 80}, {dSus, 0},
             {kMatk, 0.5}, {kMdec, 40}},
            {M{"Mod Env", "Pitch", 20}});

    program("PERC Closed Hat", {{kOut, 4}, {kAlgo, "Crown"}, {kCut, 7000}, {kRes, 10}, {kFtype, "HP"},
             {aRatio, "x11"}, {aLvl, 40}, {aWave, "Square"}, {aAtk, 0.5}, {aDec, 70}, {aSus, 0}, {aRel, 60}, {aVel, 60},
             {bRatio, "x15"}, {bFine, 30}, {bLvl, 35}, {bWave, "Square"}, {bAtk, 0.5}, {bDec, 70}, {bSus, 0},
             {bRel, 60},
             {cRatio, "x9"}, {cFine, -40}, {cLvl, 35}, {cWave, "Square"}, {cAtk, 0.5}, {cDec, 70}, {cSus, 0},
             {cRel, 60},
             {dRatio, "x13"}, {dLvl, 80}, {dAtk, 0.5}, {dDec, 100}, {dSus, 0}});

    program("PERC Open Hat", {{kAlgo, "Organ"}, {kCut, 8000}, {kRes, 15}, {kFtype, "HP"},
             {aRatio, "x16"}, {aWave, "Noise"}, {aAtk, 0.5}, {aDec, 650}, {aSus, 0}, {aRel, 400}, {aVel, 60},
             {bRatio, "x11"}, {bFine, 25}, {bLvl, 63}, {bWave, "Square"}, {bAtk, 0.5}, {bDec, 650}, {bSus, 0},
             {bRel, 400},
             {cRatio, "x15"}, {cLvl, 63}, {cWave, "Square"}, {cAtk, 0.5}, {cDec, 650}, {cSus, 0}, {cRel, 400},
             {dRatio, "x13"}, {dFine, -15}, {dLvl, 63}, {dWave, "Square"}, {dAtk, 0.5}, {dDec, 650}, {dSus, 0},
             {dRel, 400}});

    program("PERC FM Tom", {{kOut, 1}, {kTrans, -12},
             {aAtk, 0.5}, {aDec, 700}, {aSus, 0}, {aRel, 400}, {aVel, 50},
             {bRatio, "x1.5"}, {bLvl, 15}, {bAtk, 0.5}, {bDec, 100}, {bSus, 0},
             {kMatk, 0.5}, {kMdec, 180}},
            {M{"Mod Env", "Pitch", 30}});

    // LFO 1 restarts with each note, so its square gates the noise into a burst of claps.
    program("PERC Clap Burst", {{kAlgo, "Organ"}, {kCut, 1200}, {kRes, 25}, {kFtype, "BP"},
             {aRatio, "x16"}, {aLvl, 80}, {aWave, "Noise"}, {aAtk, 0.5}, {aDec, 350}, {aSus, 0}, {aRel, 200},
             {aVel, 50},
             {kL1Rate, 28}, {kL1Shape, "Square"}},
            {M{"LFO 1", "Amp", 90}});

    program("PERC Cowbell", {{kAlgo, "Organ"}, {kCut, 800}, {kRes, 30}, {kFtype, "BP"}, {kTrans, 12},
             {aLvl, 30}, {aWave, "Square"}, {aAtk, 0.5}, {aDec, 350}, {aSus, 0}, {aRel, 200}, {aVel, 50},
             {bRatio, "x1.5"}, {bFine, -18}, {bLvl, 27}, {bWave, "Square"}, {bAtk, 0.5}, {bDec, 350}, {bSus, 0},
             {bRel, 200}});

    program("PERC Woodblock", {{kOut, 3}, {kCut, 6000}, {kTrans, 12},
             {aAtk, 0.5}, {aDec, 120}, {aSus, 0}, {aRel, 80}, {aVel, 50},
             {bRatio, "x2.5"}, {bLvl, 30}, {bAtk, 0.5}, {bDec, 30}, {bSus, 0},
             {kMatk, 0.5}, {kMdec, 20}},
            {M{"Mod Env", "Pitch", 8}});

    program("PERC Conga", {{kOut, 1.5}, 
             {aAtk, 0.5}, {aDec, 500}, {aSus, 0}, {aRel, 300}, {aVel, 60},
             {bRatio, "x1.5"}, {bLvl, 20}, {bAtk, 0.5}, {bDec, 80}, {bSus, 0},
             {kMatk, 0.5}, {kMdec, 50}},
            {M{"Mod Env", "Pitch", 6}});

    program("PERC Shaker", {{kCut, 5000}, {kRes, 5}, {kFtype, "HP"}, {kTrans, 24},
             {aRatio, "x16"}, {aWave, "Noise"}, {aAtk, 15}, {aDec, 220}, {aSus, 0}, {aRel, 100}, {aVel, 70}},
            {M{"Random", "Cutoff", 15}});

    program("PERC Anvil", {{kOut, -1}, {kAlgo, "Twins"}, {kCut, 300}, {kFtype, "HP"}, {kTrans, 12},
             {aAtk, 0.5}, {aDec, 1500}, {aSus, 0}, {aRel, 800}, {aVel, 50},
             {bRatio, "x3.5"}, {bFine, 20}, {bLvl, 70}, {bAtk, 0.5}, {bDec, 600}, {bSus, 0},
             {cRatio, "x5"}, {cFine, -45}, {cLvl, 40}, {cAtk, 0.5}, {cDec, 1500}, {cSus, 0}, {cRel, 800},
             {dRatio, "x2.5"}, {dFine, 30}, {dLvl, 50}, {dAtk, 0.5}, {dDec, 600}, {dSus, 0}});

    // Effects.

    program("FX Laser Zap", {{kTrans, 12},
             {aAtk, 0.5}, {aDec, 400}, {aSus, 0}, {aRel, 200},
             {bRatio, "x2"}, {bLvl, 30}, {bAtk, 0.5}, {bDec, 300}, {bSus, 0},
             {kMatk, 0.5}, {kMdec, 250}},
            {M{"Mod Env", "Pitch", 100}});

    program("FX Data Burble", {{kOut, -0.5}, 
             {bRatio, "x3"}, {bLvl, 30},
             {kL1Rate, 12}, {kL1Shape, "S&H"}},
            {M{"LFO 1", "Pitch", 15}, M{"LFO 1", "Index", 50}});

    program("FX Riser", {{kAlgo, "Twins"}, {kCut, 400}, {kFenv, 60},
             {aWave, "Saw"}, {aAtk, 3000}, {aRel, 1000},
             {bLvl, 20}, {bAtk, 3000},
             {cRatio, "x16"}, {cLvl, 30}, {cWave, "Noise"}, {cAtk, 3000}, {cRel, 1000},
             {kL1Rate, 2}, {kMatk, 6000}, {kMsus, 100}, {kMrel, 1000}},
            {M{"Mod Env", "Pitch", 50}, M{"Mod Env", "LFO1 Rate", 60}, M{"LFO 1", "Amp", 30}});

    program("FX Ocean Waves", {{kAlgo, "Trio"}, {kCut, 600}, {kRes, 20},
             {aLvl, 0},
             {bRatio, "x16"}, {bLvl, 70}, {bWave, "Noise"}, {bAtk, 1500}, {bRel, 3000},
             {kL2Rate, 0.12}, {kL2Shape, "Sine"}},
            {M{"LFO 2", "Cutoff", 45}, M{"LFO 2", "Amp", 40}});

    program("FX Siren", {
             {bLvl, 20},
             {kL1Rate, 0.5}, {kL1Shape, "Triangle"}},
            {M{"LFO 1", "Pitch", 25}});

    program("FX Metal Drone", {{kOut, 0.5}, {kAlgo, "Twins"}, {kFb, 50}, {kSpread, 50}, {kTrans, -12},
             {aMode, "Ring"}, {aAtk, 2000}, {aRel, 4000},
             {bRatio, "x1.5"}, {bFine, 33}, {bLvl, 100}, {bAtk, 2000}, {bRel, 4000},
             {cRatio, "x0.5"}, {cLvl, 50}, {cAtk, 2000}, {cRel, 4000},
             {dRatio, "x2.5"}, {dLvl, 30},
             {kL2Rate, 0.05}},
            {M{"LFO 2", "Index", 30}});

    program("FX Glitch Grid", {{kOut, -1.5}, 
             {bRatio, "x2"}, {bLvl, 35},
             {kL1Sync, "On"}, {kL1Div, "1/16"}, {kL1Shape, "Square"},
             {kL2Sync, "On"}, {kL2Div, "1/8"}, {kL2Shape, "S&H"}},
            {M{"LFO 1", "Amp", 80}, M{"LFO 2", "Pitch", 12}, M{"LFO 2", "Pan", 60}});

    program("FX Radio Tuning", {{kCut, 1800}, {kRes, 20}, {kFtype, "BP"},
             {aLvl, 42}, {bRatio, "x7"}, {bLvl, 40},
             {kL2Rate, 0.2}, {kL2Shape, "Drift"}},
            {M{"LFO 2", "Pitch", 30}, M{"Noise", "Index", 20}});
}
