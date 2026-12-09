# DROVER

A generative sequencer firmware for VIBE FM. It drives the rest of your rig.

Its page: **[drover.stephen8n.com](https://drover.stephen8n.com/)**.

![DROVER's RHYTHM page](docs/screen.png)

- **Four tracks.** Each one is Euclidean, random within the key, or steps you set yourself.
- **Out to your gear.** Each track goes to its own MIDI channel (1 to 4 by default). One track also goes to CV and GATE.
- **Follows the clock it finds.** A DAW first, then MIDI clock, then the CLK IN jack. With none of those it runs its own clock.
- **Hear it on its own.** Each track has a small preview voice (pluck, bass, bell or blip), so it plays with nothing plugged in. Turn a voice off when it drives a synth.
- **One key for everything.** Play a key or send a MIDI note to move every track to it.

## Controls

| Control | What it does |
|---|---|
| K1–K6, or tap the tabs | RHYTHM · NOTES · OUT · SOUND · GLOBAL · SEQ |
| Encoders 1–4 | The four values on the page |
| F1–F4 | Pick track A–D |
| F5 / F6 | Mute the track / new notes for the track |
| A / B | Pick track / its preview voice |
| PLAY, STOP, PEDAL | Run and stop its own clock |
| Keys or MIDI notes | Set the key (transpose) |
| Pads | The track's steps; a tap switches the track to STEPS and toggles the step |
| OCT − / + | The track's octave |
| SEQ page | A or DATA picks a step, B sets its note, pressing DATA turns it on or off |
| HOME | Shows what every control does |

![DROVER's SEQ page](docs/seq.png)

## Install

Download `drover.zip` from the [latest release](../../releases/latest) and drop it on the VIBE FM plug-in, or load `drover.wasm` in the [web player](https://play.thefirmwarehub.com/).

## Build

With the VIBE FM SDK:

```sh
sh tools/build.sh /path/to/drover/drover
node tools/vibe-check.mjs build/drover.wasm
```

Test scripts for the SDK's runner are in `test/`.

## The page

`site/` is the page at drover.stephen8n.com (Cloudflare Pages, project `drover`). To publish it, from a folder that holds a copy of `site/` and a `package.json`:

```sh
npx wrangler pages deploy site --project-name drover --branch main
```

The fonts in `site/fonts` are Barlow, under the SIL Open Font License (`site/fonts/OFL.txt`).

## Licence

Apache-2.0. Copyright 2026 Stephen Cummins (CU_STE).
