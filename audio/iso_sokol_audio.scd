// audio/iso_sokol_audio.scd — SuperCollider procedural sound engine for iso-sokol (M3A)
// Auto-launched by ./iso-sokol or manually via: make audio
// Listens on UDP OSC port (default 57120) for:
//   /iso/step     [int terrain, float pan, float amp, int isVehicle]
//   /iso/fire     [int kind (0..9: rifle,cannon,mg,sniper,arty,grenade,bazooka,ltank,htank,harty), float pan, float amp]
//   /iso/reload   [int wkind (0..9), float pan, float amp, int isEmpty]
//   /iso/air      [int faction, float pan, float amp, int isFlyover (0=radio warning, 1=jet flyover)]
//   /iso/hit      [int kind (0=flesh/gore, 1=armor/wreck, 2=masonry), float pan, float amp, int flag (0=hit,1=kill,2=bounce)]
//   /iso/impact   [int kind (0=ricochet/dirt, 1=prop shatter, 2=HE crater blast), float pan, float amp, int iceCrack]
//   /iso/psych    [int kind (0=routed, 1=pinned, 2=frag/rankup), float pan, float amp, int flag]
//   /iso/action   [int kind (0=garrison, 1=heal, 2=resupply, 3=cover scramble), float pan, float amp, int flag]
//   /iso/collapse [int bldgKind, float pan, float amp]
//   /iso/weather  [int weatherKind (0=clear, 1=rain, 2=fog, 3=storm), float intensity, int thunder]

(
var masterBus, masterSynth, weatherSynth;

if("SC_JACK_DEFAULT_OUTPUTS".getenv.isNil) {
    "SC_JACK_DEFAULT_OUTPUTS".setenv("system");
};
if("SC_JACK_DEFAULT_INPUTS".getenv.isNil) {
    "SC_JACK_DEFAULT_INPUTS".setenv("");
};

s.options.sampleRate = 48000;
s.options.blockSize = 64;
s.options.hardwareBufferSize = 1024;
s.options.memSize = 65536;
s.options.maxNodes = 1024;
s.options.numOutputBusChannels = 2;
s.options.numInputBusChannels = 0;

s.waitForBoot({
    masterBus = Bus.audio(s, 2);

    // Master somber outdoor air reverb + brickwall limiter
    SynthDef(\iso_master, { |inBus=0, out=0|
        var dry = In.ar(inBus, 2);
        var wet = FreeVerb2.ar(dry[0], dry[1], mix: 0.18, room: 0.56, damp: 0.68);
        var sig = Limiter.ar(wet, 0.90, 0.01);
        Out.ar(out, sig);
    }).add;

    // Continuous somber wind / rain / blizzard ambient bed (smooth Lag.kr transitions)
    SynthDef(\iso_weather, { |out=0, wkind=0, intensity=0.18|
        var wk = wkind.clip(0, 3);
        var amp = Lag.kr(intensity.clip(0, 1), 1.2);
        var rainMix = Lag.kr(Select.kr(wk, [0, 1, 0, 1]), 1.2);
        var stormMix = Lag.kr(Select.kr(wk, [0, 0, 0, 1]), 1.2);
        var windLfo = LFNoise1.kr(0.18).range(160, 420) + (stormMix * 240);
        var wind = BPF.ar(PinkNoise.ar([0.45, 0.45]), windLfo, 0.35) * (0.20 + (stormMix * 0.45));
        var drone = LPF.ar(BrownNoise.ar([0.35, 0.35]), 110) * 0.25;
        var rain = HPF.ar(LPF.ar(WhiteNoise.ar([0.35, 0.35]), 4800), 900) * rainMix * 0.24;
        var sig = (wind + drone + rain) * amp * 0.35;
        Out.ar(out, sig);
    }).add;

    // Rolling thunderclap
    SynthDef(\iso_thunder, { |out=0|
        var crack = HPF.ar(WhiteNoise.ar(0.7), 650) * EnvGen.kr(Env.perc(0.005, 0.22, 1, -5));
        var rollEnv = EnvGen.kr(Env.perc(0.08, 2.8, 1, -3), doneAction: 2);
        var roll = LPF.ar(BrownNoise.ar(1.3) + PinkNoise.ar(0.4), LFNoise1.kr(3.5).range(95, 380)) * rollEnv;
        var sig = (crack + roll).tanh * 0.42;
        Out.ar(out, Pan2.ar(sig, Rand(-0.45, 0.45)));
    }).add;

    // Infantry footstep tuned per terrain: 0=road, 1=depot, 2=grass, 3=sand, 4=mud, 7=forest, 8=rubble, 9=trench
    SynthDef(\iso_step, { |out=0, terrain=2, pan=0, amp=0.25|
        var idx = terrain.clip(0, 9);
        var dur = Select.kr(idx, [0.032, 0.035, 0.055, 0.068, 0.095, 0.045, 0.040, 0.064, 0.052, 0.060]);
        var env = EnvGen.kr(Env.perc(0.003, dur, 1, -4), doneAction: 2);
        var freq = Select.kr(idx, [1650, 1450, 620, 1150, 290, 2100, 1200, 540, 1380, 480]) * Rand(0.86, 1.18);
        var grit = BPF.ar(PinkNoise.ar(0.8) + WhiteNoise.ar(0.25), freq, 0.48);
        var thud = SinOsc.ar(Select.kr(idx, [175, 160, 95, 110, 72, 190, 140, 88, 130, 84]) * Rand(0.9, 1.1)) * EnvGen.kr(Env.perc(0.002, 0.028));
        var sig = (grit * 1.15 + (thud * 0.35)) * env * amp * 0.24;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Tank, artillery & supply vehicle metallic tread clank + diesel rumble
    SynthDef(\iso_tread, { |out=0, terrain=2, pan=0, amp=0.25|
        var env = EnvGen.kr(Env.perc(0.004, 0.085, 1, -3), doneAction: 2);
        var clank = Ringz.ar(Impulse.ar(0), Rand(340, 560), 0.045) * 0.35;
        var crunch = BPF.ar(BrownNoise.ar(1.0) + PinkNoise.ar(0.4), Select.kr(terrain.clip(0, 4), [420, 400, 260, 380, 180]), 0.5);
        var rumble = LPF.ar(Saw.ar(Rand(44, 58)), 130) * 0.35;
        var sig = (clank + crunch + rumble) * env * amp * 0.28;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Rifle crack (kind=0)
    SynthDef(\iso_rifle, { |out=0, pan=0, amp=0.35|
        var crackEnv = EnvGen.kr(Env.perc(0.001, 0.022, 1, -6));
        var bodyEnv  = EnvGen.kr(Env.perc(0.002, 0.14, 1, -5), doneAction: 2);
        var crack = HPF.ar(WhiteNoise.ar(1.0), Rand(1600, 2600)) * crackEnv;
        var punch = SinOsc.ar(XLine.kr(Rand(380, 520), 85, 0.035)) * crackEnv * 0.55;
        var tail  = BPF.ar(PinkNoise.ar(0.8), Rand(650, 1100), 0.7) * bodyEnv * 0.65;
        var sig = (crack + punch + tail).tanh * amp * 0.36;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Tank cannon (kind=1)
    SynthDef(\iso_cannon, { |out=0, pan=0, amp=0.5|
        var subEnv = EnvGen.kr(Env.perc(0.002, 0.52, 1, -4), doneAction: 2);
        var blastEnv = EnvGen.kr(Env.perc(0.001, 0.28, 1, -5));
        var sub = SinOsc.ar(XLine.kr(Rand(145, 175), 34, 0.28)) * subEnv * 1.1;
        var blast = LPF.ar(WhiteNoise.ar(1.0) + BrownNoise.ar(0.9), XLine.kr(3200, 220, 0.26)) * blastEnv;
        var ring = Ringz.ar(Impulse.ar(0), Rand(680, 920), 0.12) * 0.18;
        var sig = (sub + blast + ring).tanh * amp * 0.62;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Heavy MG tight staccato burst (kind=2)
    SynthDef(\iso_mg, { |out=0, pan=0, amp=0.32|
        var env = EnvGen.kr(Env.perc(0.001, 0.075, 1, -6), doneAction: 2);
        var snap = BPF.ar(WhiteNoise.ar(1.2), Rand(1200, 1950), 0.55) * env;
        var bolt = SinOsc.ar(XLine.kr(Rand(260, 340), 75, 0.025)) * env * 0.7;
        var sig = (snap + bolt).tanh * amp * 0.34;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Sniper sharp supersonic whip crack + cold outdoor echo (kind=3)
    SynthDef(\iso_sniper, { |out=0, pan=0, amp=0.42|
        var whipEnv = EnvGen.kr(Env.perc(0.0005, 0.030, 1, -7));
        var echoEnv = EnvGen.kr(Env.perc(0.004, 0.34, 1, -4), doneAction: 2);
        var whip = HPF.ar(WhiteNoise.ar(1.3), Rand(2400, 3600)) * whipEnv;
        var core = SinOsc.ar(XLine.kr(Rand(640, 820), 95, 0.045)) * whipEnv * 0.7;
        var echo = BPF.ar(PinkNoise.ar(0.8), Rand(520, 900), 0.5) * echoEnv * 0.55;
        var sig = (whip + core + echo).tanh * amp * 0.44;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Self-Propelled Artillery heavy howitzer boom + falling shell whistle (kind=4)
    SynthDef(\iso_arty, { |out=0, pan=0, amp=0.55|
        var boomEnv = EnvGen.kr(Env.perc(0.003, 0.78, 1, -3), doneAction: 2);
        var sub = SinOsc.ar(XLine.kr(125, 26, 0.45)) * boomEnv * 1.3;
        var blast = LPF.ar(BrownNoise.ar(1.4) + WhiteNoise.ar(0.7), XLine.kr(2200, 140, 0.55)) * boomEnv;
        var whistle = SinOsc.ar(XLine.kr(1150, 420, 0.48)) * EnvGen.kr(Env.perc(0.10, 0.42)) * 0.09;
        var sig = (sub + blast + whistle).tanh * amp * 0.68;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Grenadier hollow launcher thump + pin pop (kind=5)
    SynthDef(\iso_grenade, { |out=0, pan=0, amp=0.40|
        var env = EnvGen.kr(Env.perc(0.002, 0.24, 1, -4), doneAction: 2);
        var pop = SinOsc.ar(XLine.kr(Rand(220, 280), 68, 0.08)) * env * 1.1;
        var puff = BPF.ar(PinkNoise.ar(0.9), Rand(520, 880), 0.45) * EnvGen.kr(Env.perc(0.002, 0.12));
        var sig = (pop + puff).tanh * amp * 0.44;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Bazooka AT rocket whoosh + backblast hiss (kind=6)
    SynthDef(\iso_bazooka, { |out=0, pan=0, amp=0.48|
        var env = EnvGen.kr(Env.perc(0.004, 0.42, 1, -3), doneAction: 2);
        var whoosh = BPF.ar(WhiteNoise.ar(1.2) + PinkNoise.ar(0.7), XLine.kr(2600, 460, 0.36), 0.38) * env;
        var thump = SinOsc.ar(XLine.kr(180, 44, 0.14)) * EnvGen.kr(Env.perc(0.002, 0.16)) * 0.9;
        var sig = (whoosh + thump).tanh * amp * 0.52;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Light Tank snappy 37mm autocannon bark (kind=7)
    SynthDef(\iso_light_cannon, { |out=0, pan=0, amp=0.44|
        var env = EnvGen.kr(Env.perc(0.001, 0.28, 1, -5), doneAction: 2);
        var bark = SinOsc.ar(XLine.kr(Rand(210, 260), 56, 0.14)) * env * 0.95;
        var crack = BPF.ar(WhiteNoise.ar(1.2), XLine.kr(3400, 520, 0.18), 0.5) * env;
        var sig = (bark + crack).tanh * amp * 0.50;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Heavy Tank thunderous 88/122mm cannon + steel breech ring (kind=8)
    SynthDef(\iso_heavy_cannon, { |out=0, pan=0, amp=0.60|
        var env = EnvGen.kr(Env.perc(0.002, 0.72, 1, -3), doneAction: 2);
        var sub = SinOsc.ar(XLine.kr(Rand(118, 142), 24, 0.42)) * env * 1.4;
        var blast = LPF.ar(WhiteNoise.ar(1.1) + BrownNoise.ar(1.2), XLine.kr(3600, 160, 0.42)) * env;
        var ring = Ringz.ar(Impulse.ar(0), Rand(520, 740), 0.18) * env * 0.24;
        var sig = (sub + blast + ring).tanh * amp * 0.70;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Heavy Siege Artillery massive 155mm detonation + low falling shell whistle (kind=9)
    SynthDef(\iso_heavy_arty, { |out=0, pan=0, amp=0.65|
        var env = EnvGen.kr(Env.perc(0.004, 1.05, 1, -3), doneAction: 2);
        var sub = SinOsc.ar(XLine.kr(98, 20, 0.65)) * env * 1.5;
        var blast = LPF.ar(BrownNoise.ar(1.5) + WhiteNoise.ar(0.8), XLine.kr(1800, 110, 0.78)) * env;
        var whistle = SinOsc.ar(XLine.kr(940, 310, 0.68)) * EnvGen.kr(Env.perc(0.12, 0.58)) * 0.11;
        var sig = (sub + blast + whistle).tanh * amp * 0.74;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Close Air Support: flag=0 radio target call chirp, flag=1 sweeping Doppler jet flyover
    SynthDef(\iso_air_flyover, { |out=0, pan=0, amp=0.55, isFlyover=1, dir=1|
        var fly = isFlyover.clip(0, 1);
        var dur = Select.kr(fly, [0.32, 2.35]);
        var env = EnvGen.kr(Env.perc(Select.kr(fly, [0.005, 0.45]), dur, 1, -2), doneAction: 2);
        var radio = (SinOsc.ar(1180) * EnvGen.kr(Env.perc(0.003, 0.08)) +
                     SinOsc.ar(1480) * EnvGen.kr(Env.perc(0.08, 0.12)) +
                     BPF.ar(PinkNoise.ar(0.5), 1800, 0.4) * EnvGen.kr(Env.perc(0.01, 0.24))) * 0.45;
        var dFreq = XLine.kr(1650, 240, 2.35);
        var jet = BPF.ar(WhiteNoise.ar(1.1) + BrownNoise.ar(1.0), dFreq, 0.42) +
                  LPF.ar(Saw.ar(XLine.kr(220, 72, 2.35)), 520) * 0.45;
        var sig = Select.ar(fly, [radio, jet]).tanh * env * amp * 0.58;
        var panSweep = Select.kr(fly, [pan, Line.kr(dir.neg * 0.85, dir * 0.85, 2.35)]);
        Out.ar(out, Pan2.ar(sig, panSweep.clip(-1, 1)));
    }).add;

    // Flesh hit & animated gore splat
    SynthDef(\iso_gore, { |out=0, pan=0, amp=0.3, isKill=0|
        var dur = Select.kr(isKill > 0, [0.065, 0.16]);
        var env = EnvGen.kr(Env.perc(0.002, dur, 1, -4), doneAction: 2);
        var thud = SinOsc.ar(XLine.kr(Rand(160, 230), 58, 0.05)) * 0.7;
        var wet = BPF.ar(PinkNoise.ar(1.0), XLine.kr(Rand(1200, 1900), 320, dur), 0.35) * (0.7 + (isKill * 0.6));
        var sig = (thud + wet) * env * amp * 0.32;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Armor hit clang / bounce ricochet ping / tank wreck explosion (flag: 0=pen, 1=kill, 2=bounce)
    SynthDef(\iso_wreck, { |out=0, pan=0, amp=0.45, flag=0|
        var idx = flag.clip(0, 2);
        var dur = Select.kr(idx, [0.18, 0.88, 0.24]);
        var env = EnvGen.kr(Env.perc(0.002, dur, 1, -3), doneAction: 2);
        var isKill = Select.kr(idx, [0, 1, 0]);
        var isBounce = Select.kr(idx, [0, 0, 1]);
        var clang = Mix.fill(3, { Ringz.ar(Impulse.ar(0), Rand(540, 1850), 0.12) }) * 0.20;
        var ping = SinOsc.ar(XLine.kr(Rand(2400, 3400), Rand(1100, 1650), 0.20)) * isBounce * 0.42;
        var boom = LPF.ar(BrownNoise.ar(1.2) + WhiteNoise.ar(0.6), XLine.kr(2400, 140, dur)) * (0.35 + (isKill * 0.95));
        var sub = SinOsc.ar(XLine.kr(110, 28, dur * 0.7)) * isKill * 0.85;
        var sig = (clang + ping + boom + sub).tanh * env * amp * 0.52;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Building brick/masonry/timber wall impact
    SynthDef(\iso_bldg_hit, { |out=0, pan=0, amp=0.35|
        var env = EnvGen.kr(Env.perc(0.002, 0.19, 1, -4), doneAction: 2);
        var thud = SinOsc.ar(XLine.kr(Rand(160, 220), 62, 0.07)) * 0.65;
        var brick = BPF.ar(Dust2.ar(65) + PinkNoise.ar(0.8), Rand(850, 1750), 0.42) * 1.1;
        var sig = (thud + brick).tanh * env * amp * 0.34;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Mechanical weapon reloading for all 10 weapon classes (0..9)
    SynthDef(\iso_reload, { |out=0, wkind=0, pan=0, amp=0.30, isEmpty=0|
        var wk = wkind.clip(0, 9);
        var emp = isEmpty.clip(0, 1);
        var dur = Select.kr(wk, [0.11, 0.28, 0.14, 0.15, 0.34, 0.16, 0.24, 0.19, 0.32, 0.38]);
        var baseF = Select.kr(wk, [1850, 460, 1380, 2150, 380, 920, 640, 720, 390, 310]) * Rand(0.92, 1.08);
        var env = EnvGen.kr(Env.perc(0.001, dur, 1, -4), doneAction: 2);
        var c1 = Ringz.ar(Impulse.ar(0), baseF, 0.032) * 0.55;
        var c2 = Ringz.ar(DelayN.ar(Impulse.ar(0), 0.16, Select.kr(wk, [0.042, 0.11, 0.055, 0.062, 0.13, 0.065, 0.095, 0.075, 0.125, 0.145])), baseF * 1.28, 0.045) * (1 - emp) * 0.65;
        var slide = BPF.ar(WhiteNoise.ar(0.6), baseF * 1.4, 0.25) * EnvGen.kr(Env.perc(0.005, dur * 0.65));
        var dry = HPF.ar(Impulse.ar(0), 2200) * emp * 0.9;
        var sig = (c1 + c2 + slide + dry).tanh * env * amp * 0.28;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Stray bullet ricochet / near-miss dirt kickup
    SynthDef(\iso_ricochet, { |out=0, pan=0, amp=0.28|
        var env = EnvGen.kr(Env.perc(0.001, 0.16, 1, -5), doneAction: 2);
        var whiz = SinOsc.ar(XLine.kr(Rand(1800, 3400), Rand(520, 980), 0.14)) * 0.38;
        var dirt = BPF.ar(WhiteNoise.ar(0.9), Rand(900, 1800), 0.5) * EnvGen.kr(Env.perc(0.001, 0.045));
        var sig = (whiz + dirt).tanh * env * amp * 0.26;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Collateral prop destruction (splintering trees, fences, sandbags, walls)
    SynthDef(\iso_debris_hit, { |out=0, pan=0, amp=0.34|
        var env = EnvGen.kr(Env.perc(0.002, 0.22, 1, -4), doneAction: 2);
        var snap = BPF.ar(WhiteNoise.ar(1.2), Rand(950, 2100), 0.35) * EnvGen.kr(Env.perc(0.001, 0.065));
        var crunch = BPF.ar(Dust2.ar(55) + PinkNoise.ar(0.7), Rand(420, 1100), 0.5) * env;
        var sig = (snap + crunch).tanh * env * amp * 0.34;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Heavy HE shell crater detonation + optional glacial river ice fracture
    SynthDef(\iso_blast, { |out=0, pan=0, amp=0.52, iceCrack=0|
        var ic = iceCrack.clip(0, 1);
        var env = EnvGen.kr(Env.perc(0.003, 0.68, 1, -3), doneAction: 2);
        var sub = SinOsc.ar(XLine.kr(Rand(98, 132), 26, 0.38)) * env * 1.15;
        var dirt = LPF.ar(BrownNoise.ar(1.3) + PinkNoise.ar(0.7), XLine.kr(1900, 150, 0.52)) * env;
        var ice = HPF.ar(Ringz.ar(Dust.ar(28) + Impulse.ar(0), Rand(1600, 3200), 0.09), 1200) * env * ic * 0.65;
        var sig = (sub + dirt + ice).tanh * amp * 0.56;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Building masonry collapse & falling brick/timber rumble
    SynthDef(\iso_collapse, { |out=0, pan=0, amp=0.55|
        var env = EnvGen.kr(Env.perc(0.01, 1.35, 1, -3), doneAction: 2);
        var rumble = LPF.ar(BrownNoise.ar(1.5), XLine.kr(520, 75, 1.2)) * env;
        var rubble = BPF.ar(Dust2.ar(48) * 1.4 + PinkNoise.ar(0.45), XLine.kr(1800, 420, 1.1), 0.4) * env;
        var sub = SinOsc.ar(XLine.kr(92, 24, 0.65)) * EnvGen.kr(Env.perc(0.005, 0.75)) * 0.9;
        var sig = (rumble + rubble + sub).tanh * amp * 0.62;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Subtle psychological break pulse (0=routed) / pinned hit-the-dirt drop (1) / veteran frag-rank chime (2)
    SynthDef(\iso_rout, { |out=0, pan=0, amp=0.25|
        var env = EnvGen.kr(Env.perc(0.01, 0.26, 1, -3), doneAction: 2);
        var sig = LPF.ar(Pulse.ar(XLine.kr(280, 155, 0.24), 0.35), 750) * env * amp * 0.18;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    SynthDef(\iso_pinned, { |out=0, pan=0, amp=0.24|
        var env = EnvGen.kr(Env.perc(0.004, 0.11, 1, -4), doneAction: 2);
        var thud = LPF.ar(PinkNoise.ar(1.0), 420) * env;
        var body = SinOsc.ar(XLine.kr(140, 62, 0.08)) * env * 0.6;
        var sig = (thud + body) * amp * 0.25;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    SynthDef(\iso_vet_chime, { |out=0, pan=0, amp=0.22, rankUp=0|
        var ru = rankUp.clip(0, 1);
        var dur = Select.kr(ru, [0.14, 0.36]);
        var env = EnvGen.kr(Env.perc(0.003, dur, 1, -4), doneAction: 2);
        var f1 = Select.kr(ru, [660, 587]);
        var f2 = Select.kr(ru, [990, 880]);
        var tone = SinOsc.ar(f1) * 0.5 + (SinOsc.ar(f2) * EnvGen.kr(Env.perc(0.03, dur * 0.8)) * 0.45);
        var sig = tone * env * amp * 0.16;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Tactical actions: 0=garrison door/boots, 1=medic bandage, 2=ammo crate clink, 3=cover scramble
    SynthDef(\iso_action, { |out=0, kind=0, pan=0, amp=0.26|
        var k = kind.clip(0, 3);
        var dur = Select.kr(k, [0.14, 0.18, 0.11, 0.10]);
        var env = EnvGen.kr(Env.perc(0.003, dur, 1, -4), doneAction: 2);
        var freq = Select.kr(k, [220, 1450, 1180, 680]) * Rand(0.92, 1.08);
        var sig0 = LPF.ar(BrownNoise.ar(1.0), 320) + (SinOsc.ar(XLine.kr(150, 55, 0.08)) * 0.7);
        var sig1 = BPF.ar(PinkNoise.ar(0.7), 1600, 0.35) + (SinOsc.ar(520) * 0.22);
        var sig2 = Ringz.ar(Impulse.ar(0), freq, 0.06) * 0.45 + BPF.ar(WhiteNoise.ar(0.4), 1900, 0.3);
        var sig3 = BPF.ar(PinkNoise.ar(1.1), freq, 0.45);
        var sig = Select.ar(k, [sig0, sig1, sig2, sig3]).tanh * env * amp * 0.25;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    s.sync;
    masterSynth = Synth.tail(s, \iso_master, [\inBus, masterBus, \out, 0]);
    weatherSynth = Synth.head(s, \iso_weather, [\out, masterBus, \wkind, 0, \intensity, 0.18]);

    OSCdef(\isoStep, { |msg|
        var terrain = msg[1].asInteger;
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        var isVeh = msg[4].asInteger;
        Synth.head(s, if(isVeh > 0, \iso_tread, \iso_step), [
            \out, masterBus, \terrain, terrain, \pan, pan, \amp, amp
        ]);
    }, '/iso/step');

    OSCdef(\isoFire, { |msg|
        var kind = msg[1].asInteger.clip(0, 9);
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        var defName = #[\iso_rifle, \iso_cannon, \iso_mg, \iso_sniper, \iso_arty,
                        \iso_grenade, \iso_bazooka, \iso_light_cannon, \iso_heavy_cannon, \iso_heavy_arty][kind];
        Synth.head(s, defName, [\out, masterBus, \pan, pan, \amp, amp]);
    }, '/iso/fire');

    OSCdef(\isoHit, { |msg|
        var kind = msg[1].asInteger;
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        var flag = msg[4].asInteger;
        if(kind == 2, {
            Synth.head(s, \iso_bldg_hit, [\out, masterBus, \pan, pan, \amp, amp]);
        }, {
            if(kind > 0, {
                Synth.head(s, \iso_wreck, [\out, masterBus, \pan, pan, \amp, amp, \flag, flag]);
            }, {
                Synth.head(s, \iso_gore, [\out, masterBus, \pan, pan, \amp, amp, \isKill, flag]);
            });
        });
    }, '/iso/hit');

    OSCdef(\isoReload, { |msg|
        var wk = msg[1].asInteger.clip(0, 9);
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        var emp = msg[4].asInteger;
        Synth.head(s, \iso_reload, [\out, masterBus, \wkind, wk, \pan, pan, \amp, amp, \isEmpty, emp]);
    }, '/iso/reload');

    OSCdef(\isoAir, { |msg|
        var fac = msg[1].asInteger;
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        var isFly = msg[4].asInteger.clip(0, 1);
        var dir = if(fac == 0, { 1 }, { -1 });
        Synth.head(s, \iso_air_flyover, [\out, masterBus, \pan, pan, \amp, amp, \isFlyover, isFly, \dir, dir]);
    }, '/iso/air');

    OSCdef(\isoImpact, { |msg|
        var kind = msg[1].asInteger.clip(0, 2);
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        var ice = msg[4].asInteger;
        if(kind == 2, {
            Synth.head(s, \iso_blast, [\out, masterBus, \pan, pan, \amp, amp, \iceCrack, ice]);
        }, {
            Synth.head(s, if(kind == 1, \iso_debris_hit, \iso_ricochet), [\out, masterBus, \pan, pan, \amp, amp]);
        });
    }, '/iso/impact');

    OSCdef(\isoPsych, { |msg|
        var kind = msg[1].asInteger.clip(0, 2);
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        var flag = if(msg.size > 4, { msg[4].asInteger }, { 0 });
        if(kind == 2, {
            Synth.head(s, \iso_vet_chime, [\out, masterBus, \pan, pan, \amp, amp, \rankUp, flag]);
        }, {
            Synth.head(s, if(kind == 1, \iso_pinned, \iso_rout), [\out, masterBus, \pan, pan, \amp, amp]);
        });
    }, '/iso/psych');

    OSCdef(\isoAction, { |msg|
        var kind = msg[1].asInteger.clip(0, 3);
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        Synth.head(s, \iso_action, [\out, masterBus, \kind, kind, \pan, pan, \amp, amp]);
    }, '/iso/action');

    OSCdef(\isoCollapse, { |msg|
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        Synth.head(s, \iso_collapse, [\out, masterBus, \pan, pan, \amp, amp]);
    }, '/iso/collapse');

    OSCdef(\isoWeather, { |msg|
        var wkind = msg[1].asInteger.clip(0, 3);
        var inten = msg[2].asFloat.clip(0, 1);
        var thunder = msg[3].asInteger;
        if(weatherSynth.notNil) {
            weatherSynth.set(\wkind, wkind, \intensity, inten);
        };
        if(thunder > 0) {
            Synth.head(s, \iso_thunder, [\out, masterBus]);
        };
    }, '/iso/weather');

    "[iso-sokol-audio] SuperCollider ready on UDP OSC port %".format(NetAddr.langPort).postln;
});
)
