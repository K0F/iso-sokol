// audio/iso_sokol_audio.scd — SuperCollider procedural sound engine for iso-sokol (M3A)
// Auto-launched by ./iso-sokol or manually via: make audio
// Listens on UDP OSC port (default 57120) for:
//   /iso/step     [int terrain, float pan, float amp, int isVehicle]
//   /iso/fire     [int kind (0=rifle, 1=cannon, 2=mg, 3=sniper, 4=arty), float pan, float amp]
//   /iso/hit      [int kind (0=flesh/gore, 1=armor/wreck), float pan, float amp, int isKill]
//   /iso/psych    [int kind (0=routed), float pan, float amp]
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

    // Flesh hit & animated gore splat
    SynthDef(\iso_gore, { |out=0, pan=0, amp=0.3, isKill=0|
        var dur = Select.kr(isKill > 0, [0.065, 0.16]);
        var env = EnvGen.kr(Env.perc(0.002, dur, 1, -4), doneAction: 2);
        var thud = SinOsc.ar(XLine.kr(Rand(160, 230), 58, 0.05)) * 0.7;
        var wet = BPF.ar(PinkNoise.ar(1.0), XLine.kr(Rand(1200, 1900), 320, dur), 0.35) * (0.7 + (isKill * 0.6));
        var sig = (thud + wet) * env * amp * 0.32;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Armor hit clang / tank wreck explosion
    SynthDef(\iso_wreck, { |out=0, pan=0, amp=0.45, isKill=0|
        var dur = Select.kr(isKill > 0, [0.16, 0.85]);
        var env = EnvGen.kr(Env.perc(0.002, dur, 1, -3), doneAction: 2);
        var clang = Mix.fill(3, { Ringz.ar(Impulse.ar(0), Rand(520, 1850), 0.12) }) * 0.18;
        var boom = LPF.ar(BrownNoise.ar(1.2) + WhiteNoise.ar(0.6), XLine.kr(2400, 140, dur)) * (0.4 + (isKill * 0.9));
        var sub = SinOsc.ar(XLine.kr(110, 28, dur * 0.7)) * isKill * 0.8;
        var sig = (clang + boom + sub).tanh * env * amp * 0.52;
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

    // Subtle psychological break pulse
    SynthDef(\iso_rout, { |out=0, pan=0, amp=0.25|
        var env = EnvGen.kr(Env.perc(0.01, 0.26, 1, -3), doneAction: 2);
        var sig = LPF.ar(Pulse.ar(XLine.kr(280, 155, 0.24), 0.35), 750) * env * amp * 0.18;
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
        var kind = msg[1].asInteger.clip(0, 4);
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        var defName = #[\iso_rifle, \iso_cannon, \iso_mg, \iso_sniper, \iso_arty][kind];
        Synth.head(s, defName, [\out, masterBus, \pan, pan, \amp, amp]);
    }, '/iso/fire');

    OSCdef(\isoHit, { |msg|
        var kind = msg[1].asInteger;
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        var isKill = msg[4].asInteger;
        Synth.head(s, if(kind > 0, \iso_wreck, \iso_gore), [
            \out, masterBus, \pan, pan, \amp, amp, \isKill, isKill
        ]);
    }, '/iso/hit');

    OSCdef(\isoPsych, { |msg|
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        Synth.head(s, \iso_rout, [\out, masterBus, \pan, pan, \amp, amp]);
    }, '/iso/psych');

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
