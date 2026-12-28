// audio/iso_sokol_audio.scd — SuperCollider procedural sound engine for iso-sokol
// Launch: make audio  (or: PIPEWIRE_LATENCY=1024/48000 pw-jack sclang audio/iso_sokol_audio.scd)
// Listens on UDP OSC port 57120 (sclang NetAddr.langPort) for:
//   /iso/step  [int terrain, float pan, float amp, int isVehicle]
//   /iso/fire  [int kind (0=rifle, 1=cannon), float pan, float amp]
//   /iso/hit   [int kind (0=flesh/gore, 1=armor/wreck), float pan, float amp, int isKill]
//   /iso/psych [int kind (0=routed), float pan, float amp]

(
var masterBus, masterSynth;

s.options.sampleRate = 48000;
s.options.blockSize = 64;
s.options.memSize = 65536;
s.options.maxNodes = 1024;
s.options.numOutputBusChannels = 2;

s.waitForBoot({
    masterBus = Bus.audio(s, 2);

    // Master outdoor air reverb + brickwall limiter
    SynthDef(\iso_master, { |inBus=0, out=0|
        var dry = In.ar(inBus, 2);
        var wet = FreeVerb2.ar(dry[0], dry[1], mix: 0.14, room: 0.48, damp: 0.65);
        var sig = Limiter.ar(wet, 0.90, 0.01);
        Out.ar(out, sig);
    }).add;

    // Infantry footstep tuned per terrain: 0=road, 1=depot, 2=grass, 3=sand, 4=mud
    SynthDef(\iso_step, { |out=0, terrain=2, pan=0, amp=0.25|
        var env = EnvGen.kr(Env.perc(0.003, Select.kr(terrain.clip(0, 4), [0.032, 0.035, 0.055, 0.068, 0.095]), 1, -4), doneAction: 2);
        var freq = Select.kr(terrain.clip(0, 4), [1650, 1450, 620, 1150, 290]) * Rand(0.86, 1.18);
        var rq = Select.kr(terrain.clip(0, 4), [0.35, 0.40, 0.65, 0.55, 0.45]);
        var src = PinkNoise.ar(0.8) + WhiteNoise.ar(0.25);
        var grit = BPF.ar(src, freq, rq);
        var thud = SinOsc.ar(Select.kr(terrain.clip(0, 4), [175, 160, 95, 110, 72]) * Rand(0.9, 1.1)) * EnvGen.kr(Env.perc(0.002, 0.028));
        var sig = (grit * 1.15 + (thud * 0.35)) * env * amp * 0.24;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Tank & supply vehicle metallic tread clank + diesel rumble
    SynthDef(\iso_tread, { |out=0, terrain=2, pan=0, amp=0.25|
        var env = EnvGen.kr(Env.perc(0.004, 0.085, 1, -3), doneAction: 2);
        var clank = Ringz.ar(Impulse.ar(0), Rand(340, 560), 0.045) * 0.35;
        var crunch = BPF.ar(BrownNoise.ar(1.0) + PinkNoise.ar(0.4), Select.kr(terrain.clip(0, 4), [420, 400, 260, 380, 180]), 0.5);
        var rumble = LPF.ar(Saw.ar(Rand(44, 58)), 130) * 0.35;
        var sig = (clank + crunch + rumble) * env * amp * 0.28;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Rifle crack + ballistic snap + short outdoor tail
    SynthDef(\iso_rifle, { |out=0, pan=0, amp=0.35|
        var crackEnv = EnvGen.kr(Env.perc(0.001, 0.022, 1, -6));
        var bodyEnv  = EnvGen.kr(Env.perc(0.002, 0.14, 1, -5), doneAction: 2);
        var crack = HPF.ar(WhiteNoise.ar(1.0), Rand(1600, 2600)) * crackEnv;
        var punch = SinOsc.ar(XLine.kr(Rand(380, 520), 85, 0.035)) * crackEnv * 0.55;
        var tail  = BPF.ar(PinkNoise.ar(0.8), Rand(650, 1100), 0.7) * bodyEnv * 0.65;
        var sig = (crack + punch + tail).tanh * amp * 0.36;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    // Tank cannon deep boom + muzzle shockwave + steel breech ring
    SynthDef(\iso_cannon, { |out=0, pan=0, amp=0.5|
        var subEnv = EnvGen.kr(Env.perc(0.002, 0.52, 1, -4), doneAction: 2);
        var blastEnv = EnvGen.kr(Env.perc(0.001, 0.28, 1, -5));
        var sub = SinOsc.ar(XLine.kr(Rand(145, 175), 34, 0.28)) * subEnv * 1.1;
        var blast = LPF.ar(WhiteNoise.ar(1.0) + BrownNoise.ar(0.9), XLine.kr(3200, 220, 0.26)) * blastEnv;
        var ring = Ringz.ar(Impulse.ar(0), Rand(680, 920), 0.12) * 0.18;
        var sig = (sub + blast + ring).tanh * amp * 0.62;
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

    // Subtle psychological break pulse
    SynthDef(\iso_rout, { |out=0, pan=0, amp=0.25|
        var env = EnvGen.kr(Env.perc(0.01, 0.26, 1, -3), doneAction: 2);
        var sig = LPF.ar(Pulse.ar(XLine.kr(280, 155, 0.24), 0.35), 750) * env * amp * 0.18;
        Out.ar(out, Pan2.ar(sig, pan));
    }).add;

    s.sync;
    masterSynth = Synth.tail(s, \iso_master, [\inBus, masterBus, \out, 0]);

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
        var kind = msg[1].asInteger;
        var pan = msg[2].asFloat;
        var amp = msg[3].asFloat;
        Synth.head(s, if(kind > 0, \iso_cannon, \iso_rifle), [
            \out, masterBus, \pan, pan, \amp, amp
        ]);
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

    "[iso-sokol-audio] SuperCollider ready on UDP OSC port %".format(NetAddr.langPort).postln;
});
)
