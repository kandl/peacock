// flint_kits.h - Flint's factory bank: Init, then 64 kits in eight blocks of eight.
//
// SPDX-License-Identifier: MIT
//
// A kit row: each voice's {model, tune st, decay ms, tone %, shape %, vary %, level %, pan %},
// in voice order (Kick, Snare, Clap, C.Hat, O.Hat, L.Tom, H.Tom, Perc), then Output dB, Drift,
// Drive and Tone; Vel Sens is 50 and Hat Choke on unless a kit says otherwise. Model numbers
// are the voice's own list (flint_models.h modelNames). Output levels every kit to Init's
// loudness over tests/check.py's groove (check.py --only programs --loudness lists them).

void Flint::addPrograms()
{
    program(initKit());

    // ANALOG: warm analog voices, from deep and long to tight and driven.
    program({"ANALOG Warm Circuit",
             {{0, -1.0f, 600.0f, 25.0f, 55.0f, 3.0f, 80.0f, 0.0f},   // Kick Analog
              {0, 0.0f, 200.0f, 45.0f, 60.0f, 5.0f, 72.0f, 0.0f},   // Snare Analog
              {0, 0.0f, 300.0f, 50.0f, 45.0f, 6.0f, 65.0f, 8.0f},   // Clap Analog
              {0, 0.0f, 50.0f, 55.0f, 60.0f, 6.0f, 55.0f, -18.0f},   // C.Hat Analog
              {0, 0.0f, 380.0f, 55.0f, 60.0f, 5.0f, 50.0f, -18.0f},   // O.Hat Analog
              {0, -2.0f, 500.0f, 25.0f, 35.0f, 5.0f, 68.0f, -28.0f},   // L.Tom Analog
              {0, 0.0f, 420.0f, 25.0f, 35.0f, 5.0f, 68.0f, 22.0f},   // H.Tom Analog
              {1, 0.0f, 250.0f, 50.0f, 30.0f, 6.0f, 60.0f, 35.0f}},   // Perc Cowbell
             -0.9f, 5.0f, 15.0f, -10.0f});
    program({"ANALOG Long Boom",
             {{0, -4.0f, 1400.0f, 15.0f, 40.0f, 2.0f, 80.0f, 0.0f},   // Kick Analog
              {0, 2.0f, 180.0f, 55.0f, 70.0f, 3.0f, 72.0f, 0.0f},   // Snare Analog
              {0, 0.0f, 350.0f, 45.0f, 55.0f, 4.0f, 65.0f, 8.0f},   // Clap Analog
              {0, 2.0f, 40.0f, 60.0f, 55.0f, 4.0f, 55.0f, -18.0f},   // C.Hat Analog
              {0, 2.0f, 500.0f, 60.0f, 55.0f, 3.0f, 50.0f, -18.0f},   // O.Hat Analog
              {0, -3.0f, 900.0f, 20.0f, 50.0f, 3.0f, 68.0f, -28.0f},   // L.Tom Analog
              {0, 1.0f, 800.0f, 20.0f, 50.0f, 3.0f, 68.0f, 22.0f},   // H.Tom Analog
              {1, 0.0f, 200.0f, 55.0f, 40.0f, 4.0f, 60.0f, 35.0f}},   // Perc Cowbell
             -2.2f, 0.0f, 10.0f, -5.0f});
    program({"ANALOG Tight Funk",
             {{1, 0.0f, 250.0f, 40.0f, 70.0f, 3.0f, 80.0f, 0.0f},   // Kick Hard
              {0, 4.0f, 150.0f, 60.0f, 75.0f, 5.0f, 72.0f, 0.0f},   // Snare Analog
              {0, 2.0f, 220.0f, 55.0f, 30.0f, 6.0f, 65.0f, 4.0f},   // Clap Analog
              {0, 3.0f, 30.0f, 70.0f, 65.0f, 6.0f, 55.0f, -8.0f},   // C.Hat Analog
              {0, 3.0f, 280.0f, 70.0f, 65.0f, 5.0f, 50.0f, -8.0f},   // O.Hat Analog
              {0, 0.0f, 300.0f, 30.0f, 40.0f, 5.0f, 68.0f, -14.0f},   // L.Tom Analog
              {0, 4.0f, 260.0f, 30.0f, 40.0f, 5.0f, 68.0f, 12.0f},   // H.Tom Analog
              {0, 2.0f, 120.0f, 60.0f, 30.0f, 6.0f, 60.0f, 16.0f}},   // Perc Wood
             1.2f, 0.0f, 20.0f, 5.0f});
    program({"ANALOG Hard Drive",
             {{1, -1.0f, 500.0f, 60.0f, 80.0f, 2.0f, 80.0f, 0.0f},   // Kick Hard
              {0, 1.0f, 230.0f, 65.0f, 65.0f, 4.0f, 72.0f, 0.0f},   // Snare Analog
              {0, 0.0f, 260.0f, 60.0f, 50.0f, 5.0f, 65.0f, 8.0f},   // Clap Analog
              {0, 1.0f, 45.0f, 65.0f, 70.0f, 5.0f, 55.0f, -18.0f},   // C.Hat Analog
              {0, 1.0f, 350.0f, 65.0f, 70.0f, 4.0f, 50.0f, -18.0f},   // O.Hat Analog
              {0, 0.0f, 400.0f, 50.0f, 45.0f, 4.0f, 68.0f, -28.0f},   // L.Tom Analog
              {0, 4.0f, 350.0f, 50.0f, 45.0f, 4.0f, 68.0f, 22.0f},   // H.Tom Analog
              {1, 3.0f, 180.0f, 60.0f, 35.0f, 5.0f, 60.0f, 35.0f}},   // Perc Cowbell
             -1.2f, 0.0f, 55.0f, 10.0f});
    program({"ANALOG Soft Room",
             {{0, -2.0f, 700.0f, 10.0f, 30.0f, 4.0f, 80.0f, 0.0f},   // Kick Analog
              {0, 0.0f, 300.0f, 30.0f, 40.0f, 6.0f, 72.0f, 0.0f},   // Snare Analog
              {1, 0.0f, 400.0f, 40.0f, 50.0f, 8.0f, 65.0f, -15.0f},   // Clap Crowd
              {0, 0.0f, 60.0f, 40.0f, 45.0f, 8.0f, 55.0f, -32.0f},   // C.Hat Analog
              {0, 0.0f, 450.0f, 40.0f, 45.0f, 6.0f, 50.0f, -32.0f},   // O.Hat Analog
              {1, -2.0f, 600.0f, 30.0f, 30.0f, 6.0f, 68.0f, -45.0f},   // L.Tom Skin
              {1, 2.0f, 520.0f, 30.0f, 30.0f, 6.0f, 68.0f, 40.0f},   // H.Tom Skin
              {0, 0.0f, 200.0f, 45.0f, 40.0f, 8.0f, 60.0f, 52.0f}},   // Perc Wood
             -2.0f, 5.0f, 0.0f, -25.0f});
    program({"ANALOG Cowbell Fever",
             {{0, 0.0f, 450.0f, 30.0f, 60.0f, 3.0f, 80.0f, 0.0f},   // Kick Analog
              {0, 2.0f, 200.0f, 55.0f, 60.0f, 5.0f, 72.0f, 0.0f},   // Snare Analog
              {0, 1.0f, 300.0f, 50.0f, 45.0f, 6.0f, 65.0f, 8.0f},   // Clap Analog
              {0, 1.0f, 50.0f, 60.0f, 60.0f, 6.0f, 55.0f, -18.0f},   // C.Hat Analog
              {0, 1.0f, 400.0f, 60.0f, 60.0f, 5.0f, 50.0f, -18.0f},   // O.Hat Analog
              {0, -1.0f, 450.0f, 25.0f, 40.0f, 5.0f, 68.0f, -28.0f},   // L.Tom Analog
              {0, 3.0f, 380.0f, 25.0f, 40.0f, 5.0f, 68.0f, 22.0f},   // H.Tom Analog
              {1, 0.0f, 350.0f, 55.0f, 50.0f, 6.0f, 70.0f, 35.0f}},   // Perc Cowbell
             -0.9f, 0.0f, 15.0f, 0.0f});
    program({"ANALOG Steel Pulse",
             {{0, -3.0f, 380.0f, 20.0f, 65.0f, 2.0f, 80.0f, 0.0f},   // Kick Analog
              {0, -2.0f, 120.0f, 40.0f, 80.0f, 3.0f, 72.0f, 0.0f},   // Snare Analog
              {0, -2.0f, 180.0f, 40.0f, 25.0f, 4.0f, 65.0f, 4.0f},   // Clap Analog
              {0, 5.0f, 25.0f, 75.0f, 70.0f, 4.0f, 55.0f, -8.0f},   // C.Hat Analog
              {0, 5.0f, 220.0f, 75.0f, 70.0f, 3.0f, 50.0f, -8.0f},   // O.Hat Analog
              {0, -1.0f, 250.0f, 35.0f, 30.0f, 3.0f, 68.0f, -14.0f},   // L.Tom Analog
              {0, 3.0f, 220.0f, 35.0f, 30.0f, 3.0f, 68.0f, 12.0f},   // H.Tom Analog
              {0, 5.0f, 60.0f, 70.0f, 20.0f, 4.0f, 60.0f, 16.0f}},   // Perc Wood
             1.9f, 0.0f, 10.0f, 5.0f});
    program({"ANALOG Night Drive",
             {{0, -5.0f, 900.0f, 30.0f, 50.0f, 4.0f, 80.0f, 0.0f},   // Kick Analog
              {0, -1.0f, 260.0f, 40.0f, 55.0f, 6.0f, 72.0f, 0.0f},   // Snare Analog
              {0, -1.0f, 420.0f, 40.0f, 60.0f, 8.0f, 65.0f, -15.0f},   // Clap Analog
              {1, 0.0f, 45.0f, 50.0f, 40.0f, 8.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 0.0f, 500.0f, 50.0f, 40.0f, 6.0f, 50.0f, -32.0f},   // O.Hat Noise
              {0, -3.0f, 600.0f, 30.0f, 55.0f, 6.0f, 68.0f, -45.0f},   // L.Tom Analog
              {0, 1.0f, 520.0f, 30.0f, 55.0f, 6.0f, 68.0f, 40.0f},   // H.Tom Analog
              {3, 0.0f, 120.0f, 50.0f, 50.0f, 8.0f, 60.0f, 52.0f}},   // Perc Zap
             -1.5f, 10.0f, 25.0f, -20.0f});

    // IDM: crisp FM and physical voices, detailed and a little unstable.
    program({"IDM Brittle Code",
             {{2, -2.0f, 300.0f, 55.0f, 60.0f, 9.0f, 80.0f, 0.0f},   // Kick FM
              {3, 3.0f, 140.0f, 70.0f, 60.0f, 14.0f, 72.0f, 0.0f},   // Snare Crack
              {3, 0.0f, 200.0f, 60.0f, 40.0f, 18.0f, 65.0f, -15.0f},   // Clap Crackle
              {2, 5.0f, 30.0f, 70.0f, 60.0f, 18.0f, 55.0f, -32.0f},   // C.Hat FM
              {2, 5.0f, 300.0f, 70.0f, 60.0f, 14.0f, 50.0f, -32.0f},   // O.Hat FM
              {2, -2.0f, 250.0f, 60.0f, 70.0f, 14.0f, 68.0f, -45.0f},   // L.Tom FM
              {2, 3.0f, 200.0f, 60.0f, 70.0f, 14.0f, 68.0f, 40.0f},   // H.Tom FM
              {2, 5.0f, 300.0f, 70.0f, 40.0f, 18.0f, 60.0f, 52.0f}},   // Perc Glass
             0.8f, 15.0f, 10.0f, 5.0f});
    program({"IDM Drill Glass",
             {{1, 1.0f, 220.0f, 55.0f, 75.0f, 10.0f, 80.0f, 0.0f},   // Kick Hard
              {3, 5.0f, 90.0f, 75.0f, 70.0f, 16.0f, 72.0f, 0.0f},   // Snare Crack
              {0, 5.0f, 120.0f, 70.0f, 15.0f, 20.0f, 65.0f, -15.0f},   // Clap Analog
              {1, 7.0f, 20.0f, 80.0f, 40.0f, 20.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 7.0f, 200.0f, 80.0f, 40.0f, 16.0f, 50.0f, -32.0f},   // O.Hat Noise
              {3, -3.0f, 150.0f, 60.0f, 30.0f, 16.0f, 68.0f, -45.0f},   // L.Tom Log
              {3, 2.0f, 120.0f, 60.0f, 30.0f, 16.0f, 68.0f, 40.0f},   // H.Tom Log
              {2, 7.0f, 180.0f, 80.0f, 60.0f, 20.0f, 60.0f, 52.0f}},   // Perc Glass
             1.8f, 10.0f, 10.0f, 10.0f, 65.0f, 1});
    program({"IDM Rubber Machine",
             {{2, -4.0f, 450.0f, 30.0f, 70.0f, 8.0f, 80.0f, 0.0f},   // Kick FM
              {1, 2.0f, 180.0f, 55.0f, 50.0f, 12.0f, 72.0f, 0.0f},   // Snare FM
              {2, 0.0f, 160.0f, 50.0f, 60.0f, 15.0f, 65.0f, 8.0f},   // Clap Foley
              {2, 0.0f, 45.0f, 55.0f, 70.0f, 15.0f, 55.0f, -18.0f},   // C.Hat FM
              {2, 0.0f, 400.0f, 55.0f, 70.0f, 12.0f, 50.0f, -18.0f},   // O.Hat FM
              {2, -5.0f, 400.0f, 40.0f, 80.0f, 12.0f, 68.0f, -28.0f},   // L.Tom FM
              {2, 0.0f, 350.0f, 40.0f, 80.0f, 12.0f, 68.0f, 22.0f},   // H.Tom FM
              {3, 0.0f, 150.0f, 50.0f, 60.0f, 15.0f, 60.0f, 35.0f}},   // Perc Zap
             0.2f, 20.0f, 15.0f, 0.0f});
    program({"IDM Folded Paper",
             {{3, -1.0f, 350.0f, 50.0f, 50.0f, 9.0f, 80.0f, 0.0f},   // Kick Skin
              {2, 3.0f, 200.0f, 60.0f, 70.0f, 14.0f, 72.0f, 0.0f},   // Snare Skin
              {2, 2.0f, 140.0f, 60.0f, 30.0f, 18.0f, 65.0f, -15.0f},   // Clap Foley
              {3, 4.0f, 35.0f, 65.0f, 40.0f, 18.0f, 55.0f, -32.0f},   // C.Hat Plate
              {3, 4.0f, 350.0f, 65.0f, 40.0f, 14.0f, 50.0f, -32.0f},   // O.Hat Plate
              {1, -2.0f, 300.0f, 50.0f, 30.0f, 14.0f, 68.0f, -45.0f},   // L.Tom Skin
              {1, 3.0f, 260.0f, 50.0f, 30.0f, 14.0f, 68.0f, 40.0f},   // H.Tom Skin
              {0, 3.0f, 90.0f, 70.0f, 20.0f, 18.0f, 60.0f, 52.0f}},   // Perc Wood
             1.1f, 10.0f, 0.0f, 0.0f});
    program({"IDM Acid Rain",
             {{1, 0.0f, 300.0f, 50.0f, 70.0f, 12.0f, 80.0f, 0.0f},   // Kick Hard
              {0, 3.0f, 160.0f, 70.0f, 85.0f, 20.0f, 72.0f, 0.0f},   // Snare Analog
              {3, 3.0f, 300.0f, 70.0f, 60.0f, 25.0f, 65.0f, 8.0f},   // Clap Crackle
              {1, 4.0f, 25.0f, 75.0f, 70.0f, 25.0f, 55.0f, -18.0f},   // C.Hat Noise
              {1, 4.0f, 250.0f, 75.0f, 70.0f, 20.0f, 50.0f, -18.0f},   // O.Hat Noise
              {2, 0.0f, 300.0f, 70.0f, 60.0f, 20.0f, 68.0f, -28.0f},   // L.Tom FM
              {2, 5.0f, 250.0f, 70.0f, 60.0f, 20.0f, 68.0f, 22.0f},   // H.Tom FM
              {3, 3.0f, 90.0f, 70.0f, 40.0f, 25.0f, 60.0f, 35.0f}},   // Perc Zap
             0.4f, 15.0f, 20.0f, 5.0f});
    program({"IDM Bent Wires",
             {{0, -2.0f, 400.0f, 35.0f, 80.0f, 10.0f, 80.0f, 0.0f},   // Kick Analog
              {1, -2.0f, 220.0f, 60.0f, 40.0f, 16.0f, 72.0f, 0.0f},   // Snare FM
              {1, 2.0f, 260.0f, 55.0f, 60.0f, 20.0f, 65.0f, -15.0f},   // Clap Crowd
              {2, 2.0f, 40.0f, 60.0f, 80.0f, 20.0f, 55.0f, -32.0f},   // C.Hat FM
              {2, 2.0f, 350.0f, 60.0f, 80.0f, 16.0f, 50.0f, -32.0f},   // O.Hat FM
              {0, -3.0f, 500.0f, 20.0f, 90.0f, 16.0f, 68.0f, -45.0f},   // L.Tom Analog
              {0, 2.0f, 450.0f, 20.0f, 90.0f, 16.0f, 68.0f, 40.0f},   // H.Tom Analog
              {1, -3.0f, 220.0f, 40.0f, 70.0f, 20.0f, 60.0f, 52.0f}},   // Perc Cowbell
             -0.5f, 10.0f, 10.0f, -5.0f});
    program({"IDM Pulse Lattice",
             {{2, 1.0f, 250.0f, 40.0f, 55.0f, 6.0f, 80.0f, 0.0f},   // Kick FM
              {3, 0.0f, 120.0f, 60.0f, 55.0f, 10.0f, 72.0f, 0.0f},   // Snare Crack
              {0, 3.0f, 160.0f, 60.0f, 20.0f, 12.0f, 65.0f, 4.0f},   // Clap Analog
              {0, 6.0f, 22.0f, 80.0f, 80.0f, 12.0f, 55.0f, -8.0f},   // C.Hat Analog
              {0, 6.0f, 240.0f, 80.0f, 80.0f, 10.0f, 50.0f, -8.0f},   // O.Hat Analog
              {3, 0.0f, 200.0f, 60.0f, 40.0f, 10.0f, 68.0f, -14.0f},   // L.Tom Log
              {3, 4.0f, 180.0f, 60.0f, 40.0f, 10.0f, 68.0f, 12.0f},   // H.Tom Log
              {2, 0.0f, 400.0f, 60.0f, 70.0f, 12.0f, 60.0f, 16.0f}},   // Perc Glass
             1.7f, 8.0f, 5.0f, 10.0f});
    program({"IDM Grain Swarm",
             {{3, -3.0f, 500.0f, 40.0f, 60.0f, 15.0f, 80.0f, 0.0f},   // Kick Skin
              {0, 1.0f, 200.0f, 55.0f, 90.0f, 24.0f, 72.0f, 0.0f},   // Snare Analog
              {1, 0.0f, 500.0f, 50.0f, 90.0f, 30.0f, 65.0f, -15.0f},   // Clap Crowd
              {1, 3.0f, 35.0f, 70.0f, 30.0f, 30.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 3.0f, 450.0f, 70.0f, 30.0f, 24.0f, 50.0f, -32.0f},   // O.Hat Noise
              {1, -1.0f, 400.0f, 40.0f, 40.0f, 24.0f, 68.0f, -45.0f},   // L.Tom Skin
              {1, 3.0f, 360.0f, 40.0f, 40.0f, 24.0f, 68.0f, 40.0f},   // H.Tom Skin
              {2, 4.0f, 600.0f, 60.0f, 85.0f, 30.0f, 60.0f, 52.0f}},   // Perc Glass
             -0.1f, 25.0f, 5.0f, -5.0f});

    // GLITCH: zaps, crackle and broken FM, short and restless.
    program({"GLITCH Zap Fragments",
             {{2, 2.0f, 180.0f, 70.0f, 80.0f, 18.0f, 80.0f, 0.0f},   // Kick FM
              {1, 4.0f, 100.0f, 75.0f, 30.0f, 28.0f, 72.0f, 0.0f},   // Snare FM
              {3, 5.0f, 250.0f, 80.0f, 70.0f, 35.0f, 65.0f, -15.0f},   // Clap Crackle
              {2, 8.0f, 20.0f, 85.0f, 90.0f, 35.0f, 55.0f, -32.0f},   // C.Hat FM
              {2, 8.0f, 160.0f, 85.0f, 90.0f, 28.0f, 50.0f, -32.0f},   // O.Hat FM
              {2, 0.0f, 120.0f, 80.0f, 100.0f, 28.0f, 68.0f, -45.0f},   // L.Tom FM
              {2, 5.0f, 100.0f, 80.0f, 100.0f, 28.0f, 68.0f, 40.0f},   // H.Tom FM
              {3, 5.0f, 80.0f, 80.0f, 90.0f, 35.0f, 60.0f, 52.0f}},   // Perc Zap
             1.6f, 30.0f, 25.0f, 5.0f});
    program({"GLITCH Bitten Signal",
             {{1, 2.0f, 150.0f, 70.0f, 90.0f, 15.0f, 80.0f, 0.0f},   // Kick Hard
              {3, 7.0f, 70.0f, 85.0f, 85.0f, 24.0f, 72.0f, 0.0f},   // Snare Crack
              {0, 7.0f, 90.0f, 80.0f, 10.0f, 30.0f, 65.0f, 8.0f},   // Clap Analog
              {1, 10.0f, 15.0f, 90.0f, 80.0f, 30.0f, 55.0f, -18.0f},   // C.Hat Noise
              {1, 10.0f, 120.0f, 90.0f, 80.0f, 24.0f, 50.0f, -18.0f},   // O.Hat Noise
              {2, -3.0f, 120.0f, 70.0f, 60.0f, 24.0f, 68.0f, -28.0f},   // L.Tom FM
              {2, 3.0f, 100.0f, 70.0f, 60.0f, 24.0f, 68.0f, 22.0f},   // H.Tom FM
              {3, 7.0f, 50.0f, 85.0f, 70.0f, 30.0f, 60.0f, 35.0f}},   // Perc Zap
             1.9f, 15.0f, 40.0f, 20.0f});
    program({"GLITCH Static Bloom",
             {{0, -3.0f, 600.0f, 40.0f, 60.0f, 20.0f, 80.0f, 0.0f},   // Kick Analog
              {3, 2.0f, 160.0f, 50.0f, 60.0f, 32.0f, 72.0f, 0.0f},   // Snare Crack
              {3, 0.0f, 700.0f, 50.0f, 50.0f, 40.0f, 65.0f, -15.0f},   // Clap Crackle
              {3, 6.0f, 25.0f, 70.0f, 80.0f, 40.0f, 55.0f, -32.0f},   // C.Hat Plate
              {3, 6.0f, 500.0f, 70.0f, 80.0f, 32.0f, 50.0f, -32.0f},   // O.Hat Plate
              {3, -2.0f, 140.0f, 60.0f, 40.0f, 32.0f, 68.0f, -45.0f},   // L.Tom Log
              {3, 3.0f, 110.0f, 60.0f, 40.0f, 32.0f, 68.0f, 40.0f},   // H.Tom Log
              {2, 9.0f, 250.0f, 85.0f, 90.0f, 40.0f, 60.0f, 52.0f}},   // Perc Glass
             -0.0f, 20.0f, 10.0f, 0.0f});
    program({"GLITCH Broken Modem",
             {{2, 0.0f, 220.0f, 85.0f, 40.0f, 12.0f, 80.0f, 0.0f},   // Kick FM
              {1, 6.0f, 120.0f, 80.0f, 60.0f, 20.0f, 72.0f, 0.0f},   // Snare FM
              {3, 6.0f, 180.0f, 75.0f, 40.0f, 25.0f, 65.0f, 12.0f},   // Clap Crackle
              {2, 4.0f, 30.0f, 90.0f, 30.0f, 25.0f, 55.0f, 24.0f},   // C.Hat FM
              {2, 4.0f, 260.0f, 90.0f, 30.0f, 20.0f, 50.0f, 24.0f},   // O.Hat FM
              {2, 2.0f, 80.0f, 90.0f, 60.0f, 20.0f, 68.0f, -35.0f},   // L.Tom FM
              {2, 7.0f, 70.0f, 90.0f, 60.0f, 20.0f, 68.0f, 30.0f},   // H.Tom FM
              {1, 7.0f, 90.0f, 80.0f, 80.0f, 25.0f, 60.0f, -40.0f}},   // Perc Cowbell
             1.8f, 40.0f, 15.0f, 10.0f});
    program({"GLITCH Shard Loop",
             {{1, -1.0f, 280.0f, 60.0f, 85.0f, 15.0f, 80.0f, 0.0f},   // Kick Hard
              {2, 5.0f, 110.0f, 75.0f, 70.0f, 24.0f, 72.0f, 0.0f},   // Snare Skin
              {2, 5.0f, 90.0f, 75.0f, 50.0f, 30.0f, 65.0f, -15.0f},   // Clap Foley
              {0, 9.0f, 18.0f, 85.0f, 90.0f, 30.0f, 55.0f, -32.0f},   // C.Hat Analog
              {0, 9.0f, 140.0f, 85.0f, 90.0f, 24.0f, 50.0f, -32.0f},   // O.Hat Analog
              {3, 1.0f, 100.0f, 70.0f, 60.0f, 24.0f, 68.0f, -45.0f},   // L.Tom Log
              {3, 6.0f, 90.0f, 70.0f, 60.0f, 24.0f, 68.0f, 40.0f},   // H.Tom Log
              {2, 12.0f, 120.0f, 90.0f, 50.0f, 30.0f, 60.0f, 52.0f}},   // Perc Glass
             1.7f, 15.0f, 20.0f, 10.0f});
    program({"GLITCH Spark Gap",
             {{0, 0.0f, 350.0f, 60.0f, 90.0f, 18.0f, 80.0f, 0.0f},   // Kick Analog
              {3, 4.0f, 100.0f, 85.0f, 50.0f, 28.0f, 72.0f, 0.0f},   // Snare Crack
              {3, 2.0f, 150.0f, 85.0f, 90.0f, 35.0f, 65.0f, 8.0f},   // Clap Crackle
              {1, 6.0f, 25.0f, 85.0f, 90.0f, 35.0f, 55.0f, -18.0f},   // C.Hat Noise
              {1, 6.0f, 220.0f, 85.0f, 90.0f, 28.0f, 50.0f, -18.0f},   // O.Hat Noise
              {2, -2.0f, 150.0f, 75.0f, 90.0f, 28.0f, 68.0f, -28.0f},   // L.Tom FM
              {2, 4.0f, 130.0f, 75.0f, 90.0f, 28.0f, 68.0f, 22.0f},   // H.Tom FM
              {3, 2.0f, 200.0f, 80.0f, 100.0f, 35.0f, 60.0f, 35.0f}},   // Perc Zap
             1.0f, 20.0f, 30.0f, 10.0f});
    program({"GLITCH Data Rot",
             {{3, -4.0f, 400.0f, 70.0f, 30.0f, 15.0f, 80.0f, 0.0f},   // Kick Skin
              {1, -2.0f, 250.0f, 75.0f, 70.0f, 24.0f, 72.0f, 0.0f},   // Snare FM
              {3, -3.0f, 400.0f, 60.0f, 30.0f, 30.0f, 65.0f, 12.0f},   // Clap Crackle
              {3, -2.0f, 40.0f, 80.0f, 90.0f, 30.0f, 55.0f, 24.0f},   // C.Hat Plate
              {3, -2.0f, 400.0f, 80.0f, 90.0f, 24.0f, 50.0f, 24.0f},   // O.Hat Plate
              {2, -4.0f, 300.0f, 85.0f, 30.0f, 24.0f, 68.0f, -35.0f},   // L.Tom FM
              {2, 1.0f, 260.0f, 85.0f, 30.0f, 24.0f, 68.0f, 30.0f},   // H.Tom FM
              {3, -3.0f, 300.0f, 60.0f, 50.0f, 30.0f, 60.0f, -40.0f}},   // Perc Zap
             -0.3f, 35.0f, 35.0f, -15.0f});
    program({"GLITCH Insect Logic",
             {{2, 3.0f, 160.0f, 60.0f, 70.0f, 20.0f, 80.0f, 0.0f},   // Kick FM
              {3, 9.0f, 60.0f, 90.0f, 40.0f, 32.0f, 72.0f, 0.0f},   // Snare Crack
              {1, 9.0f, 120.0f, 85.0f, 30.0f, 40.0f, 65.0f, -15.0f},   // Clap Crowd
              {2, 12.0f, 12.0f, 95.0f, 70.0f, 40.0f, 55.0f, -32.0f},   // C.Hat FM
              {2, 12.0f, 90.0f, 95.0f, 70.0f, 32.0f, 50.0f, -32.0f},   // O.Hat FM
              {3, 5.0f, 70.0f, 85.0f, 40.0f, 32.0f, 68.0f, -45.0f},   // L.Tom Log
              {3, 9.0f, 60.0f, 85.0f, 40.0f, 32.0f, 68.0f, 40.0f},   // H.Tom Log
              {2, 12.0f, 90.0f, 95.0f, 30.0f, 40.0f, 60.0f, 52.0f}},   // Perc Glass
             2.6f, 20.0f, 10.0f, 15.0f, 65.0f, 1});

    // EARTH: skins, logs, wood and hands: organic and played.
    program({"EARTH Hand Drums",
             {{3, -2.0f, 500.0f, 40.0f, 40.0f, 10.0f, 80.0f, 0.0f},   // Kick Skin
              {2, 1.0f, 250.0f, 50.0f, 30.0f, 16.0f, 72.0f, 0.0f},   // Snare Skin
              {2, 0.0f, 200.0f, 50.0f, 60.0f, 20.0f, 65.0f, -15.0f},   // Clap Foley
              {1, 2.0f, 40.0f, 45.0f, 20.0f, 20.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 2.0f, 300.0f, 45.0f, 20.0f, 16.0f, 50.0f, -32.0f},   // O.Hat Noise
              {1, -3.0f, 500.0f, 40.0f, 30.0f, 16.0f, 68.0f, -45.0f},   // L.Tom Skin
              {1, 2.0f, 420.0f, 40.0f, 30.0f, 16.0f, 68.0f, 40.0f},   // H.Tom Skin
              {0, 0.0f, 150.0f, 55.0f, 40.0f, 20.0f, 60.0f, 52.0f}},   // Perc Wood
             0.4f, 10.0f, 0.0f, -5.0f, 65.0f, 1});
    program({"EARTH Log Drum Circle",
             {{3, -4.0f, 650.0f, 30.0f, 30.0f, 12.0f, 80.0f, 0.0f},   // Kick Skin
              {2, -1.0f, 300.0f, 40.0f, 20.0f, 20.0f, 72.0f, 0.0f},   // Snare Skin
              {1, -2.0f, 300.0f, 40.0f, 60.0f, 25.0f, 65.0f, -15.0f},   // Clap Crowd
              {1, 0.0f, 50.0f, 40.0f, 25.0f, 25.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 0.0f, 300.0f, 40.0f, 25.0f, 20.0f, 50.0f, -32.0f},   // O.Hat Noise
              {3, -2.0f, 400.0f, 40.0f, 30.0f, 20.0f, 68.0f, -45.0f},   // L.Tom Log
              {3, 3.0f, 350.0f, 40.0f, 30.0f, 20.0f, 68.0f, 40.0f},   // H.Tom Log
              {0, -2.0f, 300.0f, 45.0f, 60.0f, 25.0f, 60.0f, 52.0f}},   // Perc Wood
             -0.3f, 15.0f, 0.0f, -5.0f});
    program({"EARTH Wooden Room",
             {{3, 0.0f, 300.0f, 55.0f, 50.0f, 8.0f, 80.0f, 0.0f},   // Kick Skin
              {3, -2.0f, 160.0f, 45.0f, 40.0f, 12.0f, 72.0f, 0.0f},   // Snare Crack
              {2, -2.0f, 180.0f, 45.0f, 80.0f, 15.0f, 65.0f, 8.0f},   // Clap Foley
              {1, 4.0f, 30.0f, 60.0f, 30.0f, 15.0f, 55.0f, -18.0f},   // C.Hat Noise
              {1, 4.0f, 250.0f, 60.0f, 30.0f, 12.0f, 50.0f, -18.0f},   // O.Hat Noise
              {3, -4.0f, 250.0f, 50.0f, 20.0f, 12.0f, 68.0f, -28.0f},   // L.Tom Log
              {3, 0.0f, 220.0f, 50.0f, 20.0f, 12.0f, 68.0f, 22.0f},   // H.Tom Log
              {0, 4.0f, 100.0f, 65.0f, 30.0f, 15.0f, 60.0f, 35.0f}},   // Perc Wood
             2.1f, 5.0f, 0.0f, 0.0f});
    program({"EARTH Clay Pots",
             {{3, -3.0f, 400.0f, 30.0f, 60.0f, 10.0f, 80.0f, 0.0f},   // Kick Skin
              {2, 2.0f, 200.0f, 35.0f, 15.0f, 16.0f, 72.0f, 0.0f},   // Snare Skin
              {2, 4.0f, 120.0f, 35.0f, 90.0f, 20.0f, 65.0f, -15.0f},   // Clap Foley
              {1, 5.0f, 25.0f, 50.0f, 10.0f, 20.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 5.0f, 200.0f, 50.0f, 10.0f, 16.0f, 50.0f, -32.0f},   // O.Hat Noise
              {3, 2.0f, 300.0f, 30.0f, 50.0f, 16.0f, 68.0f, -45.0f},   // L.Tom Log
              {3, 7.0f, 250.0f, 30.0f, 50.0f, 16.0f, 68.0f, 40.0f},   // H.Tom Log
              {0, 7.0f, 200.0f, 40.0f, 80.0f, 20.0f, 60.0f, 52.0f}},   // Perc Wood
             1.4f, 10.0f, 0.0f, -5.0f});
    program({"EARTH Forest Floor",
             {{3, -5.0f, 600.0f, 20.0f, 30.0f, 15.0f, 80.0f, 0.0f},   // Kick Skin
              {3, -3.0f, 120.0f, 40.0f, 30.0f, 24.0f, 72.0f, 0.0f},   // Snare Crack
              {3, -2.0f, 600.0f, 40.0f, 30.0f, 30.0f, 65.0f, -15.0f},   // Clap Crackle
              {1, -2.0f, 35.0f, 40.0f, 15.0f, 30.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, -2.0f, 400.0f, 40.0f, 15.0f, 24.0f, 50.0f, -32.0f},   // O.Hat Noise
              {1, -4.0f, 600.0f, 25.0f, 20.0f, 24.0f, 68.0f, -45.0f},   // L.Tom Skin
              {1, 0.0f, 500.0f, 25.0f, 20.0f, 24.0f, 68.0f, 40.0f},   // H.Tom Skin
              {0, -5.0f, 250.0f, 35.0f, 50.0f, 30.0f, 60.0f, 52.0f}},   // Perc Wood
             0.2f, 20.0f, 0.0f, -15.0f});
    program({"EARTH Frame Drum",
             {{3, -1.0f, 700.0f, 25.0f, 45.0f, 11.0f, 80.0f, 0.0f},   // Kick Skin
              {2, 0.0f, 400.0f, 30.0f, 10.0f, 18.0f, 72.0f, 0.0f},   // Snare Skin
              {2, -3.0f, 220.0f, 35.0f, 40.0f, 22.0f, 65.0f, 8.0f},   // Clap Foley
              {1, 1.0f, 45.0f, 55.0f, 30.0f, 22.0f, 55.0f, -18.0f},   // C.Hat Noise
              {1, 1.0f, 260.0f, 55.0f, 30.0f, 18.0f, 50.0f, -18.0f},   // O.Hat Noise
              {1, -2.0f, 650.0f, 30.0f, 40.0f, 18.0f, 68.0f, -28.0f},   // L.Tom Skin
              {1, 3.0f, 550.0f, 30.0f, 40.0f, 18.0f, 68.0f, 22.0f},   // H.Tom Skin
              {0, 1.0f, 180.0f, 50.0f, 40.0f, 22.0f, 60.0f, 35.0f}},   // Perc Wood
             -1.3f, 10.0f, 0.0f, -10.0f, 65.0f, 1});
    program({"EARTH Bamboo Rain",
             {{3, -2.0f, 350.0f, 45.0f, 50.0f, 15.0f, 80.0f, 0.0f},   // Kick Skin
              {3, 1.0f, 130.0f, 55.0f, 35.0f, 24.0f, 72.0f, 0.0f},   // Snare Crack
              {1, 3.0f, 280.0f, 55.0f, 70.0f, 30.0f, 65.0f, -15.0f},   // Clap Crowd
              {1, 6.0f, 22.0f, 65.0f, 25.0f, 30.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 6.0f, 180.0f, 65.0f, 25.0f, 24.0f, 50.0f, -32.0f},   // O.Hat Noise
              {3, 3.0f, 180.0f, 55.0f, 30.0f, 24.0f, 68.0f, -45.0f},   // L.Tom Log
              {3, 8.0f, 150.0f, 55.0f, 30.0f, 24.0f, 68.0f, 40.0f},   // H.Tom Log
              {0, 9.0f, 90.0f, 70.0f, 30.0f, 30.0f, 60.0f, 52.0f}},   // Perc Wood
             2.3f, 15.0f, 0.0f, 0.0f});
    program({"EARTH Tongue Drum",
             {{3, -3.0f, 450.0f, 35.0f, 40.0f, 9.0f, 80.0f, 0.0f},   // Kick Skin
              {2, 3.0f, 180.0f, 45.0f, 25.0f, 14.0f, 62.0f, 0.0f},   // Snare Skin
              {2, 1.0f, 150.0f, 50.0f, 50.0f, 18.0f, 65.0f, 8.0f},   // Clap Foley
              {1, 3.0f, 30.0f, 50.0f, 20.0f, 18.0f, 55.0f, -18.0f},   // C.Hat Noise
              {1, 3.0f, 220.0f, 50.0f, 20.0f, 14.0f, 50.0f, -18.0f},   // O.Hat Noise
              {3, 0.0f, 500.0f, 35.0f, 20.0f, 14.0f, 68.0f, -28.0f},   // L.Tom Log
              {3, 5.0f, 450.0f, 35.0f, 20.0f, 14.0f, 68.0f, 22.0f},   // H.Tom Log
              {0, 12.0f, 400.0f, 50.0f, 90.0f, 18.0f, 60.0f, 35.0f}},   // Perc Wood
             1.3f, 8.0f, 0.0f, -5.0f});

    // METAL: plates, bells and driven FM: struck metal.
    program({"METAL Foundry",
             {{1, -2.0f, 450.0f, 55.0f, 70.0f, 4.0f, 80.0f, 0.0f},   // Kick Hard
              {1, 0.0f, 260.0f, 60.0f, 60.0f, 6.0f, 72.0f, 0.0f},   // Snare FM
              {0, -2.0f, 260.0f, 60.0f, 40.0f, 8.0f, 65.0f, 8.0f},   // Clap Analog
              {3, 2.0f, 40.0f, 70.0f, 60.0f, 8.0f, 55.0f, -18.0f},   // C.Hat Plate
              {3, 2.0f, 700.0f, 70.0f, 60.0f, 6.0f, 50.0f, -18.0f},   // O.Hat Plate
              {2, -3.0f, 500.0f, 60.0f, 40.0f, 6.0f, 68.0f, -28.0f},   // L.Tom FM
              {2, 2.0f, 450.0f, 60.0f, 40.0f, 6.0f, 68.0f, 22.0f},   // H.Tom FM
              {1, -2.0f, 300.0f, 60.0f, 60.0f, 8.0f, 60.0f, 35.0f}},   // Perc Cowbell
             -1.3f, 5.0f, 35.0f, 5.0f});
    program({"METAL Bell Tower",
             {{0, -3.0f, 900.0f, 25.0f, 45.0f, 5.0f, 80.0f, 0.0f},   // Kick Analog
              {1, 3.0f, 400.0f, 50.0f, 70.0f, 8.0f, 72.0f, 0.0f},   // Snare FM
              {1, 0.0f, 400.0f, 50.0f, 50.0f, 10.0f, 65.0f, -15.0f},   // Clap Crowd
              {3, 5.0f, 50.0f, 60.0f, 80.0f, 10.0f, 55.0f, -32.0f},   // C.Hat Plate
              {3, 5.0f, 1200.0f, 60.0f, 80.0f, 8.0f, 50.0f, -32.0f},   // O.Hat Plate
              {2, -1.0f, 700.0f, 50.0f, 20.0f, 8.0f, 68.0f, -45.0f},   // L.Tom FM
              {2, 4.0f, 600.0f, 50.0f, 20.0f, 8.0f, 68.0f, 40.0f},   // H.Tom FM
              {2, 0.0f, 1500.0f, 50.0f, 60.0f, 10.0f, 60.0f, 52.0f}},   // Perc Glass
             -2.5f, 10.0f, 0.0f, -10.0f});
    program({"METAL Chain Mail",
             {{1, 0.0f, 300.0f, 60.0f, 80.0f, 6.0f, 80.0f, 0.0f},   // Kick Hard
              {3, 3.0f, 180.0f, 70.0f, 70.0f, 10.0f, 72.0f, 0.0f},   // Snare Crack
              {0, 3.0f, 200.0f, 70.0f, 30.0f, 12.0f, 65.0f, 8.0f},   // Clap Analog
              {2, 4.0f, 35.0f, 75.0f, 85.0f, 12.0f, 55.0f, -18.0f},   // C.Hat FM
              {2, 4.0f, 450.0f, 75.0f, 85.0f, 10.0f, 50.0f, -18.0f},   // O.Hat FM
              {2, 0.0f, 300.0f, 70.0f, 50.0f, 10.0f, 68.0f, -28.0f},   // L.Tom FM
              {2, 5.0f, 260.0f, 70.0f, 50.0f, 10.0f, 68.0f, 22.0f},   // H.Tom FM
              {1, 5.0f, 150.0f, 70.0f, 40.0f, 12.0f, 60.0f, 35.0f}},   // Perc Cowbell
             0.4f, 5.0f, 25.0f, 5.0f});
    program({"METAL Gamelan Steel",
             {{3, -2.0f, 600.0f, 35.0f, 50.0f, 6.0f, 80.0f, 0.0f},   // Kick Skin
              {1, 2.0f, 500.0f, 40.0f, 50.0f, 10.0f, 72.0f, 0.0f},   // Snare FM
              {2, 2.0f, 200.0f, 50.0f, 60.0f, 12.0f, 65.0f, -15.0f},   // Clap Foley
              {3, 7.0f, 60.0f, 55.0f, 50.0f, 12.0f, 55.0f, -32.0f},   // C.Hat Plate
              {3, 7.0f, 900.0f, 55.0f, 50.0f, 10.0f, 50.0f, -32.0f},   // O.Hat Plate
              {3, -1.0f, 600.0f, 40.0f, 20.0f, 10.0f, 68.0f, -45.0f},   // L.Tom Log
              {3, 4.0f, 550.0f, 40.0f, 20.0f, 10.0f, 68.0f, 40.0f},   // H.Tom Log
              {2, 3.0f, 1200.0f, 45.0f, 40.0f, 12.0f, 60.0f, 52.0f}},   // Perc Glass
             -1.6f, 18.0f, 0.0f, -5.0f});
    program({"METAL Pipe Works",
             {{1, -1.0f, 350.0f, 50.0f, 60.0f, 5.0f, 80.0f, 0.0f},   // Kick Hard
              {3, 0.0f, 200.0f, 60.0f, 50.0f, 8.0f, 72.0f, 0.0f},   // Snare Crack
              {0, 0.0f, 220.0f, 60.0f, 40.0f, 10.0f, 65.0f, 12.0f},   // Clap Analog
              {1, 5.0f, 35.0f, 80.0f, 85.0f, 10.0f, 55.0f, 24.0f},   // C.Hat Noise
              {1, 5.0f, 400.0f, 80.0f, 85.0f, 8.0f, 50.0f, 24.0f},   // O.Hat Noise
              {3, -5.0f, 350.0f, 60.0f, 30.0f, 8.0f, 68.0f, -35.0f},   // L.Tom Log
              {3, 0.0f, 300.0f, 60.0f, 30.0f, 8.0f, 68.0f, 30.0f},   // H.Tom Log
              {1, 4.0f, 400.0f, 60.0f, 75.0f, 10.0f, 60.0f, -40.0f}},   // Perc Cowbell
             -0.8f, 5.0f, 20.0f, 0.0f});
    program({"METAL Cymbal Wash",
             {{0, -2.0f, 700.0f, 30.0f, 55.0f, 5.0f, 80.0f, 0.0f},   // Kick Analog
              {0, 0.0f, 300.0f, 55.0f, 80.0f, 8.0f, 72.0f, 0.0f},   // Snare Analog
              {0, 0.0f, 500.0f, 55.0f, 60.0f, 10.0f, 65.0f, -15.0f},   // Clap Analog
              {3, 3.0f, 70.0f, 75.0f, 70.0f, 10.0f, 55.0f, -32.0f},   // C.Hat Plate
              {3, 3.0f, 2500.0f, 75.0f, 70.0f, 8.0f, 40.0f, -32.0f},   // O.Hat Plate
              {0, -2.0f, 600.0f, 30.0f, 40.0f, 8.0f, 68.0f, -45.0f},   // L.Tom Analog
              {0, 2.0f, 500.0f, 30.0f, 40.0f, 8.0f, 68.0f, 40.0f},   // H.Tom Analog
              {2, 5.0f, 900.0f, 70.0f, 50.0f, 10.0f, 60.0f, 52.0f}},   // Perc Glass
             -2.5f, 5.0f, 0.0f, 10.0f, 50.0f, 0});
    program({"METAL Rust Engine",
             {{1, -3.0f, 600.0f, 70.0f, 75.0f, 5.0f, 80.0f, 0.0f},   // Kick Hard
              {1, -3.0f, 300.0f, 70.0f, 40.0f, 8.0f, 72.0f, 0.0f},   // Snare FM
              {3, -2.0f, 350.0f, 60.0f, 50.0f, 10.0f, 65.0f, 8.0f},   // Clap Crackle
              {2, -2.0f, 40.0f, 70.0f, 60.0f, 10.0f, 55.0f, -18.0f},   // C.Hat FM
              {2, -2.0f, 500.0f, 70.0f, 60.0f, 8.0f, 50.0f, -18.0f},   // O.Hat FM
              {2, -6.0f, 450.0f, 75.0f, 30.0f, 8.0f, 68.0f, -28.0f},   // L.Tom FM
              {2, -2.0f, 400.0f, 75.0f, 30.0f, 8.0f, 68.0f, 22.0f},   // H.Tom FM
              {1, -5.0f, 300.0f, 70.0f, 50.0f, 10.0f, 60.0f, 35.0f}},   // Perc Cowbell
             -2.0f, 10.0f, 50.0f, -10.0f});
    program({"METAL Anvil Strike",
             {{1, 0.0f, 400.0f, 70.0f, 85.0f, 4.0f, 80.0f, 0.0f},   // Kick Hard
              {3, 2.0f, 220.0f, 75.0f, 55.0f, 6.0f, 72.0f, 0.0f},   // Snare Crack
              {0, 1.0f, 240.0f, 65.0f, 35.0f, 8.0f, 65.0f, 8.0f},   // Clap Analog
              {3, 1.0f, 45.0f, 70.0f, 55.0f, 8.0f, 55.0f, -18.0f},   // C.Hat Plate
              {3, 1.0f, 800.0f, 70.0f, 55.0f, 6.0f, 50.0f, -18.0f},   // O.Hat Plate
              {2, -2.0f, 400.0f, 65.0f, 25.0f, 6.0f, 68.0f, -28.0f},   // L.Tom FM
              {2, 3.0f, 350.0f, 65.0f, 25.0f, 6.0f, 68.0f, 22.0f},   // H.Tom FM
              {1, 0.0f, 500.0f, 75.0f, 85.0f, 8.0f, 60.0f, 35.0f}},   // Perc Cowbell
             -1.3f, 5.0f, 30.0f, 0.0f});

    // DUB: deep, dark and long: sub kicks and rooms.
    program({"DUB Deep Pressure",
             {{0, -6.0f, 1600.0f, 10.0f, 45.0f, 3.0f, 80.0f, 0.0f},   // Kick Analog
              {0, -2.0f, 350.0f, 30.0f, 40.0f, 5.0f, 72.0f, 0.0f},   // Snare Analog
              {0, -3.0f, 600.0f, 30.0f, 60.0f, 6.0f, 65.0f, 8.0f},   // Clap Analog
              {0, -1.0f, 60.0f, 35.0f, 50.0f, 6.0f, 55.0f, -18.0f},   // C.Hat Analog
              {0, -1.0f, 700.0f, 35.0f, 50.0f, 5.0f, 50.0f, -18.0f},   // O.Hat Analog
              {0, -5.0f, 900.0f, 15.0f, 50.0f, 5.0f, 68.0f, -28.0f},   // L.Tom Analog
              {0, -1.0f, 800.0f, 15.0f, 50.0f, 5.0f, 68.0f, 22.0f},   // H.Tom Analog
              {0, -4.0f, 300.0f, 35.0f, 40.0f, 6.0f, 60.0f, 35.0f}},   // Perc Wood
             -3.7f, 5.0f, 0.0f, -30.0f});
    program({"DUB Basement Steppers",
             {{0, -5.0f, 1100.0f, 20.0f, 55.0f, 4.0f, 80.0f, 0.0f},   // Kick Analog
              {2, -2.0f, 400.0f, 35.0f, 30.0f, 6.0f, 72.0f, 0.0f},   // Snare Skin
              {1, -2.0f, 600.0f, 35.0f, 70.0f, 8.0f, 65.0f, 8.0f},   // Clap Crowd
              {1, -2.0f, 45.0f, 40.0f, 30.0f, 8.0f, 55.0f, -18.0f},   // C.Hat Noise
              {1, -2.0f, 500.0f, 40.0f, 30.0f, 6.0f, 50.0f, -18.0f},   // O.Hat Noise
              {1, -4.0f, 800.0f, 25.0f, 40.0f, 6.0f, 68.0f, -28.0f},   // L.Tom Skin
              {1, 0.0f, 700.0f, 25.0f, 40.0f, 6.0f, 68.0f, 22.0f},   // H.Tom Skin
              {1, -5.0f, 250.0f, 35.0f, 40.0f, 8.0f, 60.0f, 35.0f}},   // Perc Cowbell
             -2.5f, 5.0f, 10.0f, -20.0f});
    program({"DUB Sub Rumble",
             {{2, -7.0f, 1800.0f, 15.0f, 35.0f, 3.0f, 80.0f, 0.0f},   // Kick FM
              {1, -3.0f, 400.0f, 35.0f, 50.0f, 5.0f, 72.0f, 0.0f},   // Snare FM
              {0, -4.0f, 700.0f, 25.0f, 50.0f, 6.0f, 65.0f, 4.0f},   // Clap Analog
              {0, -2.0f, 50.0f, 30.0f, 45.0f, 6.0f, 55.0f, -8.0f},   // C.Hat Analog
              {0, -2.0f, 900.0f, 30.0f, 45.0f, 5.0f, 50.0f, -8.0f},   // O.Hat Analog
              {2, -6.0f, 1000.0f, 25.0f, 40.0f, 5.0f, 68.0f, -14.0f},   // L.Tom FM
              {2, -2.0f, 900.0f, 25.0f, 40.0f, 5.0f, 68.0f, 12.0f},   // H.Tom FM
              {3, -6.0f, 400.0f, 30.0f, 40.0f, 6.0f, 60.0f, 16.0f}},   // Perc Zap
             -3.6f, 5.0f, 15.0f, -35.0f});
    program({"DUB Echo Chamber",
             {{3, -5.0f, 1200.0f, 20.0f, 50.0f, 5.0f, 80.0f, 0.0f},   // Kick Skin
              {0, -1.0f, 500.0f, 30.0f, 70.0f, 8.0f, 72.0f, 0.0f},   // Snare Analog
              {1, -1.0f, 900.0f, 30.0f, 80.0f, 10.0f, 65.0f, -15.0f},   // Clap Crowd
              {1, 0.0f, 60.0f, 35.0f, 40.0f, 10.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 0.0f, 1100.0f, 35.0f, 40.0f, 8.0f, 42.0f, -32.0f},   // O.Hat Noise
              {1, -3.0f, 1000.0f, 20.0f, 35.0f, 8.0f, 68.0f, -45.0f},   // L.Tom Skin
              {1, 1.0f, 900.0f, 20.0f, 35.0f, 8.0f, 68.0f, 40.0f},   // H.Tom Skin
              {2, -3.0f, 1200.0f, 30.0f, 70.0f, 10.0f, 60.0f, 52.0f}},   // Perc Glass
             -3.4f, 10.0f, 0.0f, -25.0f, 50.0f, 0});
    program({"DUB Heavy Weight",
             {{1, -6.0f, 1000.0f, 35.0f, 50.0f, 3.0f, 80.0f, 0.0f},   // Kick Hard
              {0, -3.0f, 380.0f, 40.0f, 50.0f, 5.0f, 72.0f, 0.0f},   // Snare Analog
              {0, -3.0f, 500.0f, 40.0f, 50.0f, 6.0f, 65.0f, 8.0f},   // Clap Analog
              {0, 0.0f, 45.0f, 45.0f, 50.0f, 6.0f, 55.0f, -18.0f},   // C.Hat Analog
              {0, 0.0f, 600.0f, 45.0f, 50.0f, 5.0f, 50.0f, -18.0f},   // O.Hat Analog
              {0, -6.0f, 800.0f, 30.0f, 60.0f, 5.0f, 68.0f, -28.0f},   // L.Tom Analog
              {0, -2.0f, 700.0f, 30.0f, 60.0f, 5.0f, 68.0f, 22.0f},   // H.Tom Analog
              {0, -6.0f, 350.0f, 35.0f, 50.0f, 6.0f, 60.0f, 35.0f}},   // Perc Wood
             -2.4f, 0.0f, 30.0f, -20.0f});
    program({"DUB Rainy Yard",
             {{0, -4.0f, 900.0f, 25.0f, 50.0f, 8.0f, 80.0f, 0.0f},   // Kick Analog
              {2, -1.0f, 350.0f, 40.0f, 40.0f, 12.0f, 72.0f, 0.0f},   // Snare Skin
              {3, -1.0f, 900.0f, 35.0f, 40.0f, 15.0f, 65.0f, -15.0f},   // Clap Crackle
              {1, 1.0f, 35.0f, 45.0f, 25.0f, 15.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 1.0f, 500.0f, 45.0f, 25.0f, 12.0f, 50.0f, -32.0f},   // O.Hat Noise
              {3, -4.0f, 500.0f, 35.0f, 25.0f, 12.0f, 68.0f, -45.0f},   // L.Tom Log
              {3, 0.0f, 450.0f, 35.0f, 25.0f, 12.0f, 68.0f, 40.0f},   // H.Tom Log
              {0, -2.0f, 400.0f, 40.0f, 60.0f, 15.0f, 60.0f, 52.0f}},   // Perc Wood
             -1.9f, 10.0f, 0.0f, -15.0f});
    program({"DUB Late Night Lab",
             {{2, -5.0f, 1300.0f, 25.0f, 55.0f, 6.0f, 80.0f, 0.0f},   // Kick FM
              {3, -3.0f, 250.0f, 35.0f, 40.0f, 10.0f, 72.0f, 0.0f},   // Snare Crack
              {2, -3.0f, 300.0f, 35.0f, 70.0f, 12.0f, 65.0f, 8.0f},   // Clap Foley
              {2, -3.0f, 50.0f, 40.0f, 60.0f, 12.0f, 55.0f, -18.0f},   // C.Hat FM
              {2, -3.0f, 800.0f, 40.0f, 60.0f, 10.0f, 50.0f, -18.0f},   // O.Hat FM
              {2, -5.0f, 700.0f, 35.0f, 50.0f, 10.0f, 68.0f, -28.0f},   // L.Tom FM
              {2, -1.0f, 600.0f, 35.0f, 50.0f, 10.0f, 68.0f, 22.0f},   // H.Tom FM
              {3, -4.0f, 500.0f, 35.0f, 60.0f, 12.0f, 60.0f, 35.0f}},   // Perc Zap
             -2.8f, 15.0f, 10.0f, -25.0f});
    program({"DUB Low Tide",
             {{3, -6.0f, 1500.0f, 15.0f, 40.0f, 5.0f, 80.0f, 0.0f},   // Kick Skin
              {2, -3.0f, 450.0f, 30.0f, 25.0f, 8.0f, 72.0f, 0.0f},   // Snare Skin
              {1, -4.0f, 800.0f, 30.0f, 60.0f, 10.0f, 65.0f, -15.0f},   // Clap Crowd
              {1, -3.0f, 50.0f, 30.0f, 20.0f, 10.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, -3.0f, 900.0f, 30.0f, 20.0f, 8.0f, 50.0f, -32.0f},   // O.Hat Noise
              {1, -6.0f, 1100.0f, 20.0f, 30.0f, 8.0f, 68.0f, -45.0f},   // L.Tom Skin
              {1, -2.0f, 1000.0f, 20.0f, 30.0f, 8.0f, 68.0f, 40.0f},   // H.Tom Skin
              {0, -6.0f, 500.0f, 30.0f, 50.0f, 10.0f, 60.0f, 52.0f}},   // Perc Wood
             -4.2f, 12.0f, 0.0f, -35.0f});

    // MICRO: tiny, bright and short: clicks, ticks and glass.
    program({"MICRO Click Grid",
             {{1, 3.0f, 90.0f, 70.0f, 80.0f, 8.0f, 80.0f, 0.0f},   // Kick Hard
              {3, 6.0f, 50.0f, 80.0f, 50.0f, 12.0f, 60.0f, 0.0f},   // Snare Crack
              {0, 6.0f, 70.0f, 75.0f, 10.0f, 15.0f, 65.0f, 4.0f},   // Clap Analog
              {1, 8.0f, 12.0f, 85.0f, 30.0f, 15.0f, 55.0f, -8.0f},   // C.Hat Noise
              {1, 8.0f, 80.0f, 85.0f, 30.0f, 12.0f, 50.0f, -8.0f},   // O.Hat Noise
              {3, 3.0f, 60.0f, 75.0f, 20.0f, 12.0f, 68.0f, -14.0f},   // L.Tom Log
              {3, 8.0f, 50.0f, 75.0f, 20.0f, 12.0f, 68.0f, 12.0f},   // H.Tom Log
              {2, 10.0f, 70.0f, 85.0f, 20.0f, 15.0f, 60.0f, 16.0f}},   // Perc Glass
             3.5f, 0.0f, 5.0f, 10.0f});
    program({"MICRO Glass Dust",
             {{0, 2.0f, 120.0f, 60.0f, 80.0f, 12.0f, 80.0f, 0.0f},   // Kick Analog
              {3, 8.0f, 40.0f, 70.0f, 30.0f, 20.0f, 55.0f, 0.0f},   // Snare Crack
              {3, 8.0f, 120.0f, 65.0f, 20.0f, 25.0f, 50.0f, -15.0f},   // Clap Crackle
              {3, 10.0f, 12.0f, 85.0f, 50.0f, 25.0f, 55.0f, -32.0f},   // C.Hat Plate
              {3, 10.0f, 90.0f, 85.0f, 50.0f, 20.0f, 50.0f, -32.0f},   // O.Hat Plate
              {3, 5.0f, 50.0f, 80.0f, 20.0f, 20.0f, 68.0f, -45.0f},   // L.Tom Log
              {3, 10.0f, 40.0f, 80.0f, 20.0f, 20.0f, 68.0f, 40.0f},   // H.Tom Log
              {2, 12.0f, 120.0f, 90.0f, 40.0f, 25.0f, 60.0f, 52.0f}},   // Perc Glass
             4.5f, 10.0f, 0.0f, 10.0f});
    program({"MICRO Tick Tock",
             {{3, 2.0f, 100.0f, 55.0f, 70.0f, 6.0f, 80.0f, 0.0f},   // Kick Skin
              {2, 7.0f, 60.0f, 65.0f, 40.0f, 10.0f, 55.0f, 0.0f},   // Snare Skin
              {2, 6.0f, 60.0f, 80.0f, 30.0f, 12.0f, 65.0f, 8.0f},   // Clap Foley
              {1, 10.0f, 10.0f, 90.0f, 20.0f, 12.0f, 55.0f, -18.0f},   // C.Hat Noise
              {1, 10.0f, 70.0f, 90.0f, 20.0f, 10.0f, 50.0f, -18.0f},   // O.Hat Noise
              {3, 2.0f, 70.0f, 75.0f, 10.0f, 10.0f, 68.0f, -28.0f},   // L.Tom Log
              {3, 7.0f, 60.0f, 75.0f, 10.0f, 10.0f, 68.0f, 22.0f},   // H.Tom Log
              {0, 10.0f, 40.0f, 85.0f, 10.0f, 12.0f, 60.0f, 35.0f}},   // Perc Wood
             5.6f, 5.0f, 0.0f, 5.0f});
    program({"MICRO Pin Drop",
             {{2, 4.0f, 110.0f, 65.0f, 50.0f, 10.0f, 80.0f, 0.0f},   // Kick FM
              {1, 9.0f, 50.0f, 80.0f, 30.0f, 16.0f, 72.0f, 0.0f},   // Snare FM
              {3, 9.0f, 90.0f, 85.0f, 10.0f, 20.0f, 65.0f, -15.0f},   // Clap Crackle
              {2, 12.0f, 10.0f, 90.0f, 40.0f, 20.0f, 55.0f, -32.0f},   // C.Hat FM
              {2, 12.0f, 60.0f, 90.0f, 40.0f, 16.0f, 50.0f, -32.0f},   // O.Hat FM
              {2, 4.0f, 60.0f, 80.0f, 30.0f, 16.0f, 68.0f, -45.0f},   // L.Tom FM
              {2, 9.0f, 50.0f, 80.0f, 30.0f, 16.0f, 68.0f, 40.0f},   // H.Tom FM
              {2, 12.0f, 200.0f, 90.0f, 70.0f, 20.0f, 60.0f, 52.0f}},   // Perc Glass
             3.7f, 10.0f, 0.0f, 5.0f});
    program({"MICRO Paper Cuts",
             {{1, 1.0f, 120.0f, 55.0f, 85.0f, 8.0f, 80.0f, 0.0f},   // Kick Hard
              {3, 4.0f, 70.0f, 70.0f, 80.0f, 12.0f, 72.0f, 0.0f},   // Snare Crack
              {2, 4.0f, 80.0f, 70.0f, 15.0f, 15.0f, 65.0f, 8.0f},   // Clap Foley
              {0, 8.0f, 12.0f, 80.0f, 60.0f, 15.0f, 55.0f, -18.0f},   // C.Hat Analog
              {0, 8.0f, 80.0f, 80.0f, 60.0f, 12.0f, 50.0f, -18.0f},   // O.Hat Analog
              {1, 2.0f, 80.0f, 70.0f, 20.0f, 12.0f, 68.0f, -28.0f},   // L.Tom Skin
              {1, 7.0f, 70.0f, 70.0f, 20.0f, 12.0f, 68.0f, 22.0f},   // H.Tom Skin
              {0, 6.0f, 60.0f, 75.0f, 15.0f, 15.0f, 60.0f, 35.0f}},   // Perc Wood
             3.2f, 5.0f, 10.0f, 5.0f});
    program({"MICRO Circuit Bent",
             {{2, 3.0f, 130.0f, 75.0f, 90.0f, 12.0f, 80.0f, 0.0f},   // Kick FM
              {1, 8.0f, 60.0f, 85.0f, 60.0f, 20.0f, 72.0f, 0.0f},   // Snare FM
              {0, 8.0f, 80.0f, 80.0f, 10.0f, 25.0f, 65.0f, 12.0f},   // Clap Analog
              {2, 10.0f, 14.0f, 85.0f, 85.0f, 25.0f, 55.0f, 24.0f},   // C.Hat FM
              {2, 10.0f, 90.0f, 85.0f, 85.0f, 20.0f, 50.0f, 24.0f},   // O.Hat FM
              {2, 3.0f, 70.0f, 85.0f, 80.0f, 20.0f, 68.0f, -35.0f},   // L.Tom FM
              {2, 8.0f, 60.0f, 85.0f, 80.0f, 20.0f, 68.0f, 30.0f},   // H.Tom FM
              {3, 8.0f, 50.0f, 85.0f, 60.0f, 25.0f, 60.0f, -40.0f}},   // Perc Zap
             2.9f, 15.0f, 15.0f, 5.0f});
    program({"MICRO Sand Grains",
             {{3, 0.0f, 150.0f, 40.0f, 50.0f, 15.0f, 80.0f, 0.0f},   // Kick Skin
              {0, 5.0f, 70.0f, 70.0f, 75.0f, 24.0f, 58.0f, 0.0f},   // Snare Analog
              {1, 6.0f, 120.0f, 70.0f, 40.0f, 30.0f, 65.0f, -15.0f},   // Clap Crowd
              {1, 9.0f, 15.0f, 80.0f, 15.0f, 30.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 9.0f, 110.0f, 80.0f, 15.0f, 24.0f, 50.0f, -32.0f},   // O.Hat Noise
              {1, 2.0f, 100.0f, 60.0f, 25.0f, 24.0f, 68.0f, -45.0f},   // L.Tom Skin
              {1, 7.0f, 90.0f, 60.0f, 25.0f, 24.0f, 68.0f, 40.0f},   // H.Tom Skin
              {0, 9.0f, 50.0f, 80.0f, 20.0f, 30.0f, 60.0f, 52.0f}},   // Perc Wood
             4.8f, 10.0f, 0.0f, 0.0f});
    program({"MICRO Crystal Lattice",
             {{0, 3.0f, 140.0f, 55.0f, 75.0f, 9.0f, 80.0f, 0.0f},   // Kick Analog
              {3, 7.0f, 60.0f, 68.0f, 40.0f, 14.0f, 55.0f, 0.0f},   // Snare Crack
              {3, 7.0f, 100.0f, 65.0f, 20.0f, 18.0f, 50.0f, -15.0f},   // Clap Crackle
              {3, 9.0f, 14.0f, 85.0f, 80.0f, 18.0f, 55.0f, -32.0f},   // C.Hat Plate
              {3, 9.0f, 100.0f, 85.0f, 80.0f, 14.0f, 50.0f, -32.0f},   // O.Hat Plate
              {3, 4.0f, 70.0f, 85.0f, 20.0f, 14.0f, 68.0f, -45.0f},   // L.Tom Log
              {3, 9.0f, 60.0f, 85.0f, 20.0f, 14.0f, 68.0f, 40.0f},   // H.Tom Log
              {2, 9.0f, 300.0f, 90.0f, 80.0f, 18.0f, 60.0f, 52.0f}},   // Perc Glass
             3.2f, 8.0f, 0.0f, 10.0f});

    // CINEMA: impacts: long, heavy and wide.
    program({"CINEMA Titan Impact",
             {{1, -5.0f, 2500.0f, 50.0f, 70.0f, 4.0f, 80.0f, 0.0f},   // Kick Hard
              {2, -3.0f, 900.0f, 45.0f, 60.0f, 6.0f, 72.0f, 0.0f},   // Snare Skin
              {1, -3.0f, 1200.0f, 45.0f, 80.0f, 8.0f, 65.0f, -15.0f},   // Clap Crowd
              {3, -2.0f, 70.0f, 55.0f, 50.0f, 8.0f, 55.0f, -32.0f},   // C.Hat Plate
              {3, -2.0f, 2500.0f, 55.0f, 50.0f, 6.0f, 50.0f, -32.0f},   // O.Hat Plate
              {1, -6.0f, 2000.0f, 40.0f, 60.0f, 6.0f, 68.0f, -45.0f},   // L.Tom Skin
              {1, -2.0f, 1800.0f, 40.0f, 60.0f, 6.0f, 68.0f, 40.0f},   // H.Tom Skin
              {2, -5.0f, 2500.0f, 40.0f, 60.0f, 8.0f, 60.0f, 52.0f}},   // Perc Glass
             -5.4f, 5.0f, 35.0f, -10.0f, 40.0f, 1});
    program({"CINEMA Trailer Hits",
             {{0, -6.0f, 2200.0f, 40.0f, 80.0f, 4.0f, 80.0f, 0.0f},   // Kick Analog
              {0, -2.0f, 700.0f, 50.0f, 80.0f, 6.0f, 72.0f, 0.0f},   // Snare Analog
              {1, -2.0f, 1000.0f, 50.0f, 90.0f, 8.0f, 65.0f, -15.0f},   // Clap Crowd
              {1, 0.0f, 60.0f, 60.0f, 40.0f, 8.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 0.0f, 1500.0f, 60.0f, 40.0f, 6.0f, 50.0f, -32.0f},   // O.Hat Noise
              {0, -6.0f, 1800.0f, 30.0f, 70.0f, 6.0f, 68.0f, -45.0f},   // L.Tom Analog
              {0, -2.0f, 1600.0f, 30.0f, 70.0f, 6.0f, 68.0f, 40.0f},   // H.Tom Analog
              {3, -5.0f, 900.0f, 40.0f, 80.0f, 8.0f, 60.0f, 52.0f}},   // Perc Zap
             -4.2f, 0.0f, 45.0f, -5.0f, 40.0f, 1});
    program({"CINEMA Iron Doors",
             {{3, -4.0f, 1500.0f, 50.0f, 60.0f, 5.0f, 80.0f, 0.0f},   // Kick Skin
              {1, -4.0f, 900.0f, 55.0f, 50.0f, 8.0f, 72.0f, 0.0f},   // Snare FM
              {2, -4.0f, 500.0f, 45.0f, 70.0f, 10.0f, 65.0f, 8.0f},   // Clap Foley
              {3, -4.0f, 60.0f, 55.0f, 70.0f, 10.0f, 55.0f, -18.0f},   // C.Hat Plate
              {3, -4.0f, 2000.0f, 55.0f, 70.0f, 8.0f, 50.0f, -18.0f},   // O.Hat Plate
              {2, -6.0f, 1500.0f, 50.0f, 40.0f, 8.0f, 68.0f, -28.0f},   // L.Tom FM
              {2, -2.0f, 1400.0f, 50.0f, 40.0f, 8.0f, 68.0f, 22.0f},   // H.Tom FM
              {1, -6.0f, 1200.0f, 50.0f, 70.0f, 10.0f, 60.0f, 35.0f}},   // Perc Cowbell
             -5.3f, 5.0f, 30.0f, 0.0f});
    program({"CINEMA Dust Storm",
             {{0, -5.0f, 1800.0f, 30.0f, 55.0f, 8.0f, 80.0f, 0.0f},   // Kick Analog
              {0, -2.0f, 800.0f, 40.0f, 95.0f, 12.0f, 72.0f, 0.0f},   // Snare Analog
              {3, -3.0f, 1600.0f, 45.0f, 60.0f, 15.0f, 65.0f, -15.0f},   // Clap Crackle
              {1, -1.0f, 80.0f, 50.0f, 25.0f, 15.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, -1.0f, 2200.0f, 50.0f, 25.0f, 12.0f, 50.0f, -32.0f},   // O.Hat Noise
              {1, -5.0f, 1500.0f, 30.0f, 40.0f, 12.0f, 68.0f, -45.0f},   // L.Tom Skin
              {1, -1.0f, 1400.0f, 30.0f, 40.0f, 12.0f, 68.0f, 40.0f},   // H.Tom Skin
              {2, -4.0f, 1800.0f, 40.0f, 70.0f, 15.0f, 60.0f, 52.0f}},   // Perc Glass
             -4.3f, 20.0f, 0.0f, -15.0f});
    program({"CINEMA Monolith",
             {{2, -6.0f, 3000.0f, 30.0f, 50.0f, 4.0f, 80.0f, 0.0f},   // Kick FM
              {1, -5.0f, 1200.0f, 40.0f, 40.0f, 6.0f, 72.0f, 0.0f},   // Snare FM
              {1, -5.0f, 1400.0f, 35.0f, 70.0f, 8.0f, 65.0f, -15.0f},   // Clap Crowd
              {3, -5.0f, 80.0f, 40.0f, 60.0f, 8.0f, 55.0f, -32.0f},   // C.Hat Plate
              {3, -5.0f, 3000.0f, 40.0f, 60.0f, 6.0f, 50.0f, -32.0f},   // O.Hat Plate
              {2, -7.0f, 2200.0f, 35.0f, 30.0f, 6.0f, 68.0f, -45.0f},   // L.Tom FM
              {2, -3.0f, 2000.0f, 35.0f, 30.0f, 6.0f, 68.0f, 40.0f},   // H.Tom FM
              {2, -7.0f, 3000.0f, 35.0f, 60.0f, 8.0f, 60.0f, 52.0f}},   // Perc Glass
             -6.1f, 10.0f, 10.0f, -25.0f});
    program({"CINEMA War Drums",
             {{3, -5.0f, 1400.0f, 45.0f, 55.0f, 8.0f, 80.0f, 0.0f},   // Kick Skin
              {2, -2.0f, 800.0f, 50.0f, 40.0f, 12.0f, 72.0f, 0.0f},   // Snare Skin
              {1, -3.0f, 900.0f, 50.0f, 80.0f, 15.0f, 65.0f, -15.0f},   // Clap Crowd
              {1, 0.0f, 60.0f, 50.0f, 25.0f, 15.0f, 55.0f, -32.0f},   // C.Hat Noise
              {1, 0.0f, 1200.0f, 50.0f, 25.0f, 12.0f, 50.0f, -32.0f},   // O.Hat Noise
              {1, -7.0f, 1600.0f, 40.0f, 45.0f, 12.0f, 68.0f, -45.0f},   // L.Tom Skin
              {1, -2.0f, 1400.0f, 40.0f, 45.0f, 12.0f, 68.0f, 40.0f},   // H.Tom Skin
              {0, -6.0f, 700.0f, 45.0f, 60.0f, 15.0f, 60.0f, 52.0f}},   // Perc Wood
             -3.9f, 5.0f, 25.0f, -10.0f, 60.0f, 1});
    program({"CINEMA Collapse",
             {{1, -4.0f, 2000.0f, 60.0f, 75.0f, 6.0f, 80.0f, 0.0f},   // Kick Hard
              {3, -3.0f, 700.0f, 60.0f, 60.0f, 10.0f, 72.0f, 0.0f},   // Snare Crack
              {3, -4.0f, 2000.0f, 55.0f, 50.0f, 12.0f, 65.0f, 8.0f},   // Clap Crackle
              {2, -3.0f, 60.0f, 60.0f, 70.0f, 12.0f, 55.0f, -18.0f},   // C.Hat FM
              {2, -3.0f, 2000.0f, 60.0f, 70.0f, 10.0f, 50.0f, -18.0f},   // O.Hat FM
              {2, -6.0f, 1700.0f, 60.0f, 70.0f, 10.0f, 68.0f, -28.0f},   // L.Tom FM
              {2, -2.0f, 1500.0f, 60.0f, 70.0f, 10.0f, 68.0f, 22.0f},   // H.Tom FM
              {3, -6.0f, 1500.0f, 50.0f, 90.0f, 12.0f, 60.0f, 35.0f}},   // Perc Zap
             -5.2f, 15.0f, 40.0f, -10.0f});
    program({"CINEMA Deep Space",
             {{0, -7.0f, 3500.0f, 15.0f, 40.0f, 5.0f, 80.0f, 0.0f},   // Kick Analog
              {1, -3.0f, 1500.0f, 35.0f, 70.0f, 8.0f, 72.0f, 0.0f},   // Snare FM
              {1, -3.0f, 2000.0f, 30.0f, 90.0f, 10.0f, 65.0f, -15.0f},   // Clap Crowd
              {3, 0.0f, 90.0f, 45.0f, 80.0f, 10.0f, 55.0f, -32.0f},   // C.Hat Plate
              {3, 0.0f, 3500.0f, 45.0f, 80.0f, 8.0f, 42.0f, -32.0f},   // O.Hat Plate
              {0, -5.0f, 2500.0f, 20.0f, 80.0f, 8.0f, 68.0f, -45.0f},   // L.Tom Analog
              {0, -1.0f, 2200.0f, 20.0f, 80.0f, 8.0f, 68.0f, 40.0f},   // H.Tom Analog
              {2, -2.0f, 3500.0f, 40.0f, 90.0f, 10.0f, 60.0f, 52.0f}},   // Perc Glass
             -6.2f, 15.0f, 0.0f, -30.0f});
}
