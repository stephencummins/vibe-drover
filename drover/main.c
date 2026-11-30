// SPDX-License-Identifier: Apache-2.0 – Copyright 2026 Stephen Cummins (CU_STE).
// DROVER – a generative sequencer that drives the rest of the rig. Four tracks, each Euclidean, random within the key, or
// steps of your own; each to a MIDI channel, and one of them to CV + GATE. It follows a DAW, an external MIDI clock or
// the CLK IN jack, or is the master clock itself. A small voice per track lets you hear it with nothing plugged in.
//
//   K1-K6  = RHYTHM · NOTES · OUT · SOUND · GLOBAL · SEQ (or tap the tab row)      encoders 1-4 = the four values shown
//   F1-F4  = track A-D     F5 = MUTE     F6 = NEW (new notes for the track)          A = track     B = its voice
//   PLAY   = run / stop (own clock)      STOP = stop      PEDAL = run / stop        keys / MIDI notes = the key (transpose)
//   pads   = the track's steps (a tap makes the track STEPS and toggles the step)   OCT -/+ = the track's octave
//   SEQ page: A or DATA = the step, B = its note, DATA pressed = on / off           HOME = what every control does
#include "vibe.h"
#include "vibe_dsp.h"
#include "vibe_gfx.h"
// the SDK brings these (AGENTS.md, hard rule 1); its headers leave them undeclared
void *memcpy(void *d, const void *s, unsigned long n);
int memcmp(const void *a, const void *b, unsigned long n);
char *strncpy(char *d, const char *s, unsigned long n);
int strcmp(const char *a, const char *b);

// Two flows: the audio owns the clock, the positions, the notes of every step (deg[], gate_r[]), every MIDI byte, CV and
// gate and the voices. The events own steps_on[] (bytes) and the parameters. Everything else the events want from the
// audio goes through one single-writer ring of 32-bit commands (cmd[]).
VIBE_PARALLEL_AUDIO

#define NT 4                 // tracks
#define MAXLEN 32            // steps a track
enum { M_EUCLID, M_RANDOM, M_STEPS };
enum { V_PLUCK, V_BASS, V_BELL, V_BLIP, V_OFF };
// per-track parameters, in this order, NTP of them
enum { TP_MODE, TP_LEN, TP_HITS, TP_ROT, TP_LOW, TP_RANGE, TP_CHANGE, TP_CHANCE, TP_CHAN, TP_VEL, TP_GATE, TP_RATE,
       TP_VOICE, TP_LEVEL, TP_MUTE, NTP };
// global parameters after the tracks
enum { G_TEMPO = NT * NTP, G_SWING, G_KEY, G_SCALE, G_CV, G_LOCAL, G_CLKIN, G_SELECT, P_COUNT };
#define TP(t, p) ((t) * NTP + (p))

static const char *const MODES[3] = { "EUCLID", "RANDOM", "STEPS" };
static const char *const VOICES[5] = { "PLUCK", "BASS", "BELL", "BLIP", "OFF" };
static const char *const RATES[6] = { "1/4", "1/8", "1/8T", "1/16", "1/16T", "1/32" };
static const float RATE16[6] = { 4.0f, 2.0f, 4.0f / 3.0f, 1.0f, 2.0f / 3.0f, 0.5f };   // a step in 16ths
static const char *const KEYS[12] = { "C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B" };
static const char *const SCALES[10] = { "MAJOR", "MINOR", "DORIAN", "PHRYGIAN", "MIXOLYD", "HARM MIN", "PENTA MAJ",
  "PENTA MIN", "BLUES", "CHROMATIC" };
static const uint16_t SCALE_MASK[10] = {   // bit n = n semitones above the key
  0xAB5, 0x5AD, 0x6AD, 0x5AB, 0x6B5, 0x9AD, 0x295, 0x4A9, 0x4E9, 0xFFF };
static const char *const CVT[5] = { "OFF", "A", "B", "C", "D" };
static const char *const ONOFF[2] = { "OFF", "ON" };
static const char *const CLKIN[3] = { "1/16", "1/8", "1/4" };
static const char *const TRK[4] = { "A", "B", "C", "D" };
static const char *const CH[16] = { "1", "2", "3", "4", "5", "6", "7", "8", "9", "10", "11", "12", "13", "14", "15", "16" };
static const uint32_t TCOL[NT] = { 0xFF6A1A, 0x40E0D0, 0xE6C229, 0xC77DFF };

// defaults per track: mode len hits rot low range change chance chan vel gate rate voice level mute
static const float TDEF[NT][NTP] = {
  { M_EUCLID, 16, 5, 0, 36, 3, 10, 100, 1, 100, 60, 3, V_BASS, 0.8f, 0 },
  { M_EUCLID, 12, 7, 0, 55, 7, 25, 100, 2, 90, 40, 3, V_PLUCK, 0.6f, 0 },
  { M_RANDOM, 16, 5, 0, 67, 8, 40, 100, 3, 80, 80, 1, V_BELL, 0.5f, 0 },
  { M_EUCLID, 8, 3, 1, 79, 5, 60, 70, 4, 70, 25, 3, V_BLIP, 0.45f, 0 } };

static vibe_param PARAMS[P_COUNT];
static const char *GROUPS[P_COUNT];
static char ids[P_COUNT][16], names[P_COUNT][16], groups[NT][16];
static const vibe_card CARDS[] = { { "RHYTHM", 3, 0 }, { "NOTES", 3, 0 }, { "OUT", 3, 0 }, { "SOUND", 3, 0 },
  { "CLOCK", 6, "own tempo, or the DAW / MIDI clock / CLK IN leads" }, { "KEY", 6, "every track plays in it" } };

static float SR;
static inline float P(int i) { return vibe_param_get(i); }
static inline int PI(int i) { float v = vibe_param_get(i); return (int)(v + (v >= 0 ? 0.5f : -0.5f)); }

// ---- events → audio ------------------------------------------------------------------------------------------------
enum { C_RUN, C_NEW, C_DEG, C_AUD_ON, C_AUD_OFF };
static volatile uint32_t cmd[64];
static volatile int cmd_head;   // the events'
static int cmd_tail;            // the audio's
static void send_cmd(int type, int t, int a, int b)
{
  int h = cmd_head;
  cmd[h & 63] = (uint32_t)type | (uint32_t)t << 8 | (uint32_t)(a & 255) << 16 | (uint32_t)(b & 255) << 24;
  VIBE_RELEASE(); cmd_head = h + 1;
}

// ---- state ---------------------------------------------------------------------------------------------------------
static volatile uint8_t steps_on[NT][MAXLEN];   // the events' (STEPS mode)
static volatile uint8_t deg[NT][MAXLEN];        // the audio's: each step's scale degree
static volatile uint8_t gate_r[NT][MAXLEN];     // the audio's: each step's chance to be a hit in RANDOM mode
static volatile int cur_step[NT] = { -1, -1, -1, -1 }, cur_note[NT] = { -1, -1, -1, -1 }, flash[NT];   // audio → display
static volatile int running, source;            // the audio's: 0 own, 1 host/MIDI clock, 2 CLK IN
static volatile int clk_count;                  // the events': CLK IN pulses
static volatile float clk_period = 0.125f;      // the events': seconds between them
static int page, sel, cursor, help, dirty, save_wait;   // the events'

static uint32_t rng = 0x2545F491u;
static inline uint32_t rnd(void) { uint32_t x = rng; x ^= x << 13; x ^= x >> 17; x ^= x << 5; return rng = x; }
static inline float rndf(void) { return (float)(rnd() >> 8) * (1.0f / 16777216.0f); }

// the audio's clock and notes
static double pos16;                    // own clock / host position, in 16ths
static long long last_abs[NT];
static int note_out[NT] = { -1, -1, -1, -1 }, chan_out[NT], gate_left[NT], aud_note[NT] = { -1, -1, -1, -1 };
static int seen_clk, clk_frames, follow_clk;
static int cv_held = -1;

typedef struct { float ph, ph2, env, lp, f, amp; int type; } voice;
static voice V[NT];

static int in_scale(int n, int key, int mask) { return (mask >> (((n - key) % 12 + 12) % 12)) & 1; }
static int scale_up(int low, int d, int key, int mask)   // degree d counted from the first note in the key at or above low
{
  int n = low, c = -1;
  for (int i = 0; i < 400; i++, n++) if (in_scale(n, key, mask) && ++c == d) break;
  return n < 0 ? 0 : n > 127 ? 127 : n;
}
static int is_hit(int t, int s, int mode, int len, int hits, int rot)
{
  if (mode == M_STEPS) return steps_on[t][s];
  if (mode == M_RANDOM) return (int)gate_r[t][s] * len < hits * 256;
  if (hits <= 0) return 0;
  int i = ((s - rot) % len + len) % len;
  return (i * hits) % len < hits;
}
static void reroll(int t, int range, int all_gates)
{
  for (int s = 0; s < MAXLEN; s++) { deg[t][s] = (uint8_t)(rnd() % (unsigned)(range < 1 ? 1 : range)); if (all_gates) gate_r[t][s] = (uint8_t)(rnd() >> 24); }
}

// ---- storage ---------------------------------------------------------------------------------------------------------
typedef struct { char magic[4]; int version, count; uint8_t on[NT][MAXLEN], dg[NT][MAXLEN], gr[NT][MAXLEN]; float p[P_COUNT]; } saved;
static saved S;
static void save_now(void)
{
  memcpy(S.magic, "DROV", 4); S.version = 1; S.count = P_COUNT;
  for (int t = 0; t < NT; t++) for (int s = 0; s < MAXLEN; s++) { S.on[t][s] = steps_on[t][s]; S.dg[t][s] = deg[t][s]; S.gr[t][s] = gate_r[t][s]; }
  for (int i = 0; i < P_COUNT; i++) S.p[i] = P(i);
  vibe_store_write("drover.state", &S, (int)sizeof S);
  dirty = 0;
}

static void scale_to_host(void) { vibe_scale_set(PI(G_KEY), PI(G_SCALE), 0); }
static void labels(void)
{
  static const char *const K[6] = { "RHYTHM", "NOTES", "OUT", "SOUND", "GLOBAL", "SEQ" };
  for (int k = 0; k < 6; k++) vibe_label(VB_K1 + k, K[k]);
  for (int t = 0; t < NT; t++) vibe_label(VB_F1 + t, TRK[t]);
  vibe_label(VB_F5, "MUTE"); vibe_label(VB_F6, "NEW"); vibe_label(VB_PLAY, "RUN");
}

static int track_param(int t, int p, const char *id, const char *name, float mn, float mx, const char *unit, int steps, const char *const *ch, const char *card)
{
  int i = TP(t, p);
  if (p == TP_LEVEL) { char *d = ids[i]; memcpy(d, "mix_", 4); d[4] = (char)('1' + t); memcpy(d + 5, "_level", 7); }
  else if (p == TP_MUTE) { char *d = ids[i]; memcpy(d, "mix_", 4); d[4] = (char)('1' + t); memcpy(d + 5, "_mute", 6); }
  else { ids[i][0] = (char)('a' + t); ids[i][1] = '_'; strncpy(ids[i] + 2, id, 13); }
  names[i][0] = (char)('A' + t); names[i][1] = ' '; strncpy(names[i] + 2, name, 13);
  PARAMS[i] = (vibe_param){ ids[i], names[i], mn, mx, TDEF[t][p], unit, steps, ch };
  // "A · RHYTHM": tab A, card RHYTHM
  static char g[NT][4][20];
  int c = !strcmp(card, "RHYTHM") ? 0 : !strcmp(card, "NOTES") ? 1 : !strcmp(card, "OUT") ? 2 : 3;
  if (!g[t][c][0]) { g[t][c][0] = (char)('A' + t); memcpy(g[t][c] + 1, " · ", 4); strncpy(g[t][c] + 5, card, 14); }
  GROUPS[i] = g[t][c];
  return i;
}

void vibe_on_init(float sample_rate)
{
  SR = sample_rate;
  for (int t = 0; t < NT; t++) {
    track_param(t, TP_MODE, "mode", "Mode", 0, 2, "", 3, MODES, "RHYTHM");
    track_param(t, TP_LEN, "len", "Length", 1, MAXLEN, "", MAXLEN, 0, "RHYTHM");
    track_param(t, TP_HITS, "hits", "Hits", 0, MAXLEN, "", MAXLEN + 1, 0, "RHYTHM");
    track_param(t, TP_ROT, "rot", "Rotate", 0, MAXLEN - 1, "", MAXLEN, 0, "RHYTHM");
    track_param(t, TP_LOW, "low", "Lowest", 24, 96, "", 73, 0, "NOTES");
    track_param(t, TP_RANGE, "range", "Range", 1, 15, "", 15, 0, "NOTES");
    track_param(t, TP_CHANGE, "change", "Change", 0, 100, "%", 0, 0, "NOTES");
    track_param(t, TP_CHANCE, "chance", "Chance", 0, 100, "%", 0, 0, "NOTES");
    track_param(t, TP_CHAN, "chan", "Channel", 1, 16, "", 16, CH, "OUT");
    track_param(t, TP_VEL, "vel", "Velocity", 1, 127, "", 127, 0, "OUT");
    track_param(t, TP_GATE, "gate", "Gate", 5, 100, "%", 0, 0, "OUT");
    track_param(t, TP_RATE, "rate", "Rate", 0, 5, "", 6, RATES, "OUT");
    track_param(t, TP_VOICE, "voice", "Voice", 0, 4, "", 5, VOICES, "SOUND");
    track_param(t, TP_LEVEL, "level", "Level", 0, 1, "", 0, 0, "SOUND");
    track_param(t, TP_MUTE, "mute", "Mute", 0, 1, "", 2, ONOFF, "SOUND");
  }
  PARAMS[G_TEMPO] = (vibe_param){ "tempo", "Tempo", 40, 240, 112, "BPM", 0, 0 };
  PARAMS[G_SWING] = (vibe_param){ "swing", "Swing", 0, 75, 0, "%", 0, 0 };
  PARAMS[G_KEY] = (vibe_param){ "key", "Key", 0, 11, 2, "", 12, KEYS };
  PARAMS[G_SCALE] = (vibe_param){ "scale", "Scale", 0, 9, 1, "", 10, SCALES };
  PARAMS[G_CV] = (vibe_param){ "cv_track", "CV + Gate", 0, 4, 1, "", 5, CVT };
  PARAMS[G_LOCAL] = (vibe_param){ "local", "Voices", 0, 1, 1, "", 2, ONOFF };
  PARAMS[G_CLKIN] = (vibe_param){ "clk_in", "CLK IN pulse", 0, 2, 0, "", 3, CLKIN };
  PARAMS[G_SELECT] = (vibe_param){ "mix_select", "Track", 1, 4, 1, "", 4, TRK };
  GROUPS[G_TEMPO] = GROUPS[G_SWING] = GROUPS[G_CLKIN] = "GLOBAL · CLOCK";
  GROUPS[G_KEY] = GROUPS[G_SCALE] = GROUPS[G_CV] = GROUPS[G_LOCAL] = GROUPS[G_SELECT] = "GLOBAL · KEY";
  (void)groups;
  vibe_params(PARAMS, P_COUNT);
  vibe_param_groups(GROUPS);
  vibe_editor_cards(CARDS, 6);
  for (int t = 0; t < NT; t++) {
    vibe_editor_control(TP(t, TP_MODE), VIBE_CTL_MENU); vibe_editor_control(TP(t, TP_RATE), VIBE_CTL_MENU);
    vibe_editor_control(TP(t, TP_VOICE), VIBE_CTL_MENU); vibe_editor_control(TP(t, TP_CHAN), VIBE_CTL_MENU);
    vibe_editor_control(TP(t, TP_MUTE), VIBE_CTL_TOGGLE); vibe_editor_control(TP(t, TP_LEVEL), VIBE_CTL_SLIDER);
    vibe_editor_tab_color(TRK[t], TCOL[t]);
  }
  vibe_editor_control(G_KEY, VIBE_CTL_MENU); vibe_editor_control(G_SCALE, VIBE_CTL_MENU);
  vibe_editor_control(G_CV, VIBE_CTL_MENU); vibe_editor_control(G_LOCAL, VIBE_CTL_TOGGLE);
  vibe_editor_control(G_CLKIN, VIBE_CTL_MENU);
  vibe_editor_accent(0xFF6A1A);
  vibe_param_help(TP(0, TP_CHANGE), "How often a step gets a new note each time it plays: 0 locks the melody");
  vibe_param_help(G_CV, "Which track plays CV OUT (1 V/oct, C2 = 0 V) and GATE OUT");
  vibe_param_help(G_CLKIN, "What one pulse on CLK IN counts as, when no DAW or MIDI clock leads");

  // the pattern: from the card, else new
  for (int t = 0; t < NT; t++) { reroll(t, (int)TDEF[t][TP_RANGE], 1); for (int s = 0; s < MAXLEN; s++) steps_on[t][s] = (uint8_t)is_hit(t, s, M_EUCLID, 16, 4, 0); }
  if (vibe_store_read("drover.state", &S, (int)sizeof S) == (int)sizeof S && !memcmp(S.magic, "DROV", 4) && S.count == P_COUNT) {
    for (int t = 0; t < NT; t++) for (int s = 0; s < MAXLEN; s++) { steps_on[t][s] = S.on[t][s]; deg[t][s] = S.dg[t][s]; gate_r[t][s] = S.gr[t][s]; }
    for (int i = 0; i < P_COUNT; i++) vibe_param_set(i, S.p[i]);
  }
  vibe_notes(VIBE_NOTES);
  vibe_tempo_set(P(G_TEMPO));
  vibe_clock_out(1);
  scale_to_host();
  vf_mode(VF_ON_HOLD);
  vf_clicks(1);
  labels();
  for (int t = 0; t < NT; t++) last_abs[t] = -1;
}

// ---- the audio -------------------------------------------------------------------------------------------------------
static void note_off(int t, int f)
{
  if (note_out[t] < 0) return;
  vibe_midi_send_at((uint8_t)(0x80 | chan_out[t]), (uint8_t)note_out[t], 0, f);
  if (cv_held == t) { vibe_gate_out(0); cv_held = -1; }
  note_out[t] = -1;
}
static void voice_on(int t, int note, float vel)
{
  voice *v = &V[t];
  v->type = PI(TP(t, TP_VOICE));
  v->f = vd_mtof((float)(note - (v->type == V_BASS ? 12 : 0))) / SR;
  v->env = 1.0f; v->amp = vel * P(TP(t, TP_LEVEL)); v->ph2 = 0.0f;
}
static void fire(int t, int s, int f, double step_frames, int key, int mask, int trans)
{
  int mode = PI(TP(t, TP_MODE)), len = PI(TP(t, TP_LEN)), range = PI(TP(t, TP_RANGE));
  if (rndf() * 100.0f < P(TP(t, TP_CHANGE))) { deg[t][s] = (uint8_t)(rnd() % (unsigned)range); if (mode == M_RANDOM) gate_r[t][s] = (uint8_t)(rnd() >> 24); }
  if (deg[t][s] >= range) deg[t][s] = (uint8_t)(deg[t][s] % range);
  cur_step[t] = s;
  note_off(t, f);
  if (!is_hit(t, s, mode, len, PI(TP(t, TP_HITS)), PI(TP(t, TP_ROT))) || PI(TP(t, TP_MUTE))) return;
  if (rndf() * 100.0f >= P(TP(t, TP_CHANCE))) return;
  int note = scale_up(PI(TP(t, TP_LOW)) + trans, deg[t][s], key, mask);
  int vel = PI(TP(t, TP_VEL)) + (s == 0 ? 0 : -(int)(rnd() % 12u));   // a little life; the first step is the accent
  if (vel < 1) vel = 1;
  chan_out[t] = PI(TP(t, TP_CHAN)) - 1;
  vibe_midi_send_at((uint8_t)(0x90 | chan_out[t]), (uint8_t)note, (uint8_t)vel, f);
  note_out[t] = note; cur_note[t] = note; flash[t]++;
  gate_left[t] = (int)(P(TP(t, TP_GATE)) / 100.0f * (float)step_frames); if (gate_left[t] < 1) gate_left[t] = 1;
  if (PI(G_CV) == t + 1) {
    float volts = (float)(note - 36) / 12.0f;
    vibe_cv_out(volts < 0 ? 0 : volts > 5 ? 5 : volts); vibe_gate_out(1); cv_held = t;
  }
  if (PI(G_LOCAL)) voice_on(t, note, (float)vel / 127.0f);
}
static void all_off(int f) { for (int t = 0; t < NT; t++) { note_off(t, f); last_abs[t] = -1; cur_step[t] = -1; } }

static float render(voice *v)
{
  if (v->env < 0.0004f || v->type == V_OFF) return 0.0f;
  float o = 0.0f;
  v->ph += v->f; if (v->ph >= 1.0f) v->ph -= 1.0f;
  switch (v->type) {
  case V_PLUCK: { float x = vd_saw(v->ph, v->f); float c = 0.04f + 0.5f * v->env * v->env; v->lp += (x - v->lp) * c; o = v->lp; v->env *= 0.99975f; } break;
  case V_BASS: { float x = vd_square(v->ph, v->f) * 0.7f + vd_sin(v->ph) * 0.6f; float c = 0.03f + 0.25f * v->env; v->lp += (x - v->lp) * c; o = v->lp; v->env *= 0.99985f; } break;
  case V_BELL: { v->ph2 += v->f * 3.5f; if (v->ph2 >= 1.0f) v->ph2 -= 1.0f; o = vd_sin(v->ph + 0.35f * v->env * vd_sin(v->ph2)); v->env *= 0.99993f; } break;
  case V_BLIP: o = vd_sin(v->ph) * (v->env > 0.5f ? 1.0f : v->env * 2.0f); v->env *= 0.9992f; break;
  }
  return o * v->env * v->amp;
}

void vibe_on_audio(const float *in, float *l, float *r, int n)
{
  (void)in;
  // the events' commands
  int h = cmd_head;
  if (h != cmd_tail) VIBE_ACQUIRE();
  while (cmd_tail != h) {
    uint32_t c = cmd[cmd_tail & 63]; cmd_tail++;
    int type = c & 255, t = (c >> 8) & 255, a = (c >> 16) & 255, b = (c >> 24) & 255;
    if (type == C_RUN && source == 0) {
      if (a && !running) { running = 1; pos16 = 0.0; for (int i = 0; i < NT; i++) last_abs[i] = -1; vibe_transport_out(1); }
      else if (!a && running) { running = 0; all_off(0); vibe_transport_out(0); }
    }
    if (type == C_NEW && t < NT) reroll(t, PI(TP(t, TP_RANGE)), PI(TP(t, TP_MODE)) == M_RANDOM);
    if (type == C_DEG && t < NT && a < MAXLEN) deg[t][a] = (uint8_t)b;
    if (type == C_AUD_ON && t < NT) {
      if (aud_note[t] >= 0) vibe_midi_send((uint8_t)(0x80 | (PI(TP(t, TP_CHAN)) - 1)), (uint8_t)aud_note[t], 0);
      aud_note[t] = a; vibe_midi_send((uint8_t)(0x90 | (PI(TP(t, TP_CHAN)) - 1)), (uint8_t)a, (uint8_t)(b ? b : 1));
      voice_on(t, a, (float)b / 127.0f);
    }
    if (type == C_AUD_OFF && t < NT && aud_note[t] == a) { vibe_midi_send((uint8_t)(0x80 | (PI(TP(t, TP_CHAN)) - 1)), (uint8_t)a, 0); aud_note[t] = -1; }
  }

  // who leads: the DAW / a MIDI clock, else CLK IN, else our own clock
  const vibe_transport_info *tp = vibe_transport();
  int host = tp->has && tp->bpm > 0.0f;
  int cc = clk_count;
  if (cc != seen_clk) { if (!follow_clk && !host) { follow_clk = 1; for (int i = 0; i < NT; i++) last_abs[i] = -1; vibe_transport_out(1); } seen_clk = cc; clk_frames = 0; }
  float cper = clk_period < 0.01f ? 0.01f : clk_period;
  if (follow_clk && (host || clk_frames > (int)((cper * 2.0f + 0.5f) * SR))) { follow_clk = 0; all_off(0); vibe_transport_out(0); }
  int src = host ? 1 : follow_clk ? 2 : 0;
  if (src != source) { all_off(0); if (source == 0 && running) { running = 0; vibe_transport_out(0); } source = src; }
  int play; float bpm;
  float unit = PI(G_CLKIN) == 0 ? 1.0f : PI(G_CLKIN) == 1 ? 2.0f : 4.0f;   // 16ths a CLK IN pulse
  if (src == 1) { play = tp->playing; bpm = tp->bpm; pos16 = tp->beat * 4.0; if (!play && note_out[0] + note_out[1] + note_out[2] + note_out[3] > -4) all_off(0); }
  else if (src == 2) { play = 1; bpm = 60.0f / (cper * (4.0f / unit)); float fr = (float)clk_frames / (cper * SR); pos16 = ((double)(cc - 1) + (fr > 0.999f ? 0.999f : fr)) * unit; }
  else { play = running; bpm = P(G_TEMPO); }
  double per = (double)bpm / 60.0 * 4.0 / (double)SR;   // 16ths a frame
  double clk_cap = (double)cc * unit - 1e-6;
  double frames16 = 1.0 / per;
  int key = PI(G_KEY), sci = PI(G_SCALE), mask = SCALE_MASK[sci < 0 ? 0 : sci > 9 ? 9 : sci];
  int trans = 0; { float cv = vibe_cv_in(); if (cv > 0.04f || cv < -0.04f) trans = (int)(cv * 12.0f + (cv > 0 ? 0.5f : -0.5f)); }
  float sw = P(G_SWING) / 100.0f * 0.5f;   // the second 16th of each pair, late by this much of a 16th
  double rate[NT]; int len[NT];
  for (int t = 0; t < NT; t++) { int ri = PI(TP(t, TP_RATE)); rate[t] = RATE16[ri < 0 ? 0 : ri > 5 ? 5 : ri]; len[t] = PI(TP(t, TP_LEN)); if (len[t] < 1) len[t] = 1; }
  static const float PAN[NT] = { 0.5f, 0.35f, 0.65f, 0.45f };

  for (int f = 0; f < n; f++) {
    if (play && pos16 >= 0.0) {
      double pr = (double)(long long)(pos16 / 2.0) * 2.0, fr = pos16 - pr, w;   // swing: warp each pair of 16ths
      w = fr < 1.0 + sw ? fr / (1.0 + sw) : 1.0 + (fr - 1.0 - sw) / (1.0 - sw);
      double wp = pr + w;   // (only a DAW jumps back – its loop; our clock and CLK IN only go forward)
      for (int t = 0; t < NT; t++) {
        long long a = (long long)(wp / rate[t]);
        if (a != last_abs[t] && (src == 1 || a > last_abs[t])) { last_abs[t] = a; fire(t, (int)(a % len[t]), f, frames16 * rate[t], key, mask, trans); }
      }
      pos16 += per;
      if (src == 2 && pos16 > clk_cap) pos16 = clk_cap;   // never past the next CLK IN pulse
    }
    float L = 0.0f, R = 0.0f;
    for (int t = 0; t < NT; t++) {
      if (note_out[t] >= 0 && --gate_left[t] <= 0) note_off(t, f);
      float o = render(&V[t]) * 0.3f;
      L += o * (1.0f - PAN[t]); R += o * PAN[t];
    }
    l[f] = vd_tanh(L * 1.4f); r[f] = vd_tanh(R * 1.4f);
  }
  if (src == 2) clk_frames += n;
  if (!play) for (int t = 0; t < NT; t++) cur_step[t] = -1;
}

// ---- the events --------------------------------------------------------------------------------------------------------
static int page_param(int pg, int e)   // the parameter encoder e (0-3) works on this page, -1 none
{
  static const int TPG[4][4] = { { TP_MODE, TP_LEN, TP_HITS, TP_ROT }, { TP_LOW, TP_RANGE, TP_CHANGE, TP_CHANCE },
    { TP_CHAN, TP_VEL, TP_GATE, TP_RATE }, { TP_VOICE, TP_LEVEL, -1, -1 } };
  if (pg < 3) return TP(sel, TPG[pg][e]);
  if (pg == 3) return e < 2 ? TP(sel, TPG[3][e]) : e == 2 ? G_CV : G_LOCAL;
  if (pg == 4) { static const int G[4] = { G_TEMPO, G_SWING, G_KEY, G_SCALE }; return G[e]; }
  return -1;
}
static void set_param(int i, float v)
{
  const vibe_param *d = &PARAMS[i];
  if (v < d->min) v = d->min; if (v > d->max) v = d->max;
  vibe_param_set(i, v); dirty = 1;
  if (i == G_TEMPO) vibe_tempo_set(v);
  if (i == G_KEY || i == G_SCALE) scale_to_host();
}
static void turn(int i, float det)
{
  const vibe_param *d = &PARAMS[i];
  float step = d->steps > 1 ? (d->max - d->min) / (float)(d->steps - 1) : (d->max - d->min) / 100.0f;
  if (i == G_TEMPO) step = 1.0f;
  float v = P(i) + det * step;
  if (d->steps > 1) v = d->min + (float)(int)((v - d->min) / step + (det > 0 ? 0.5f : -0.5f) + (v >= d->min ? 0.0f : -1.0f)) * step;
  set_param(i, v);
}
static void select_track(int t) { if (t < 0) t = 0; if (t >= NT) t = NT - 1; sel = t; vibe_param_set(G_SELECT, (float)(t + 1)); if (cursor >= PI(TP(sel, TP_LEN))) cursor = 0; }
static void make_steps(int t)   // the track becomes STEPS with what it plays now
{
  int mode = PI(TP(t, TP_MODE));
  if (mode == M_STEPS) return;
  int len = PI(TP(t, TP_LEN)), hits = PI(TP(t, TP_HITS)), rot = PI(TP(t, TP_ROT));
  for (int s = 0; s < MAXLEN; s++) steps_on[t][s] = (uint8_t)(s < len && is_hit(t, s, mode, len, hits, rot));
  set_param(TP(t, TP_MODE), M_STEPS);
}
static void toggle_step(int t, int s) { make_steps(t); steps_on[t][s] ^= 1; dirty = 1; }
static void set_cursor(int c) { int len = PI(TP(sel, TP_LEN)); cursor = ((c % len) + len) % len; }

#define LANE_Y 74
#define LANE_H 30
#define STEP_X 72
#define STEP_W 398
static int shift, held_key = -1;

void vibe_on_event(const vibe_event *e)
{
  int id, fr = vf_event(e, &id);
  if (fr != VF_NO) return;
  switch (e->type) {
  case VIBE_EV_BUTTON:
    if (e->id == VB_SHIFT) shift = e->down;
    if (!e->down) break;
    if (e->id == VB_HOME) { help = !help; break; }
    if (e->id == VB_RETURN) { if (help) help = 0; else page = 0; break; }
    if (e->id >= VB_K1 && e->id <= VB_K6) { page = e->id - VB_K1; help = 0; }
    else if (e->id >= VB_F1 && e->id <= VB_F4) select_track(e->id - VB_F1);
    else if (e->id == VB_F5) set_param(TP(sel, TP_MUTE), PI(TP(sel, TP_MUTE)) ? 0 : 1);
    else if (e->id == VB_F6) { send_cmd(C_NEW, sel, 0, 0); dirty = 1; }
    else if (e->id == VB_PLAY) send_cmd(C_RUN, 0, !running, 0);
    else if (e->id == VB_STOP) send_cmd(C_RUN, 0, 0, 0);
    else if (e->id == VB_OCT_DOWN) set_param(TP(sel, TP_LOW), P(TP(sel, TP_LOW)) - 12);
    else if (e->id == VB_OCT_UP) set_param(TP(sel, TP_LOW), P(TP(sel, TP_LOW)) + 12);
    else if (e->id == VB_DATA_PUSH || e->id == VB_ENTER) { if (page == 5) toggle_step(sel, cursor); }
    break;
  case VIBE_EV_ENCODER: {
    if (e->id <= VE_4) { int p = page == 5 ? -1 : page_param(page, e->id - VE_1);
      if (page == 5) { if (e->id == VE_1) set_cursor(cursor + (e->value > 0 ? 1 : -1)); else if (e->id == VE_2) { int d = deg[sel][cursor] + (e->value > 0 ? 1 : -1), rg = PI(TP(sel, TP_RANGE)); d = d < 0 ? 0 : d >= rg ? rg - 1 : d; send_cmd(C_DEG, sel, cursor, d); dirty = 1; } else if (e->id == VE_3 && ((e->value > 0) != (steps_on[sel][cursor] != 0) || PI(TP(sel, TP_MODE)) != M_STEPS)) { make_steps(sel); steps_on[sel][cursor] = e->value > 0; dirty = 1; } }
      else if (p >= 0) turn(p, e->value);
    }
    else if (e->id == VE_A) { if (page == 5) set_cursor(cursor + (e->value > 0 ? 1 : -1)); else select_track(sel + (e->value > 0 ? 1 : -1)); }
    else if (e->id == VE_B) { if (page == 5) { int d = deg[sel][cursor] + (e->value > 0 ? 1 : -1), rg = PI(TP(sel, TP_RANGE)); d = d < 0 ? 0 : d >= rg ? rg - 1 : d; send_cmd(C_DEG, sel, cursor, d); dirty = 1; } else turn(TP(sel, TP_VOICE), e->value > 0 ? 1.0f : -1.0f); }
    else if (e->id == VE_DATA) { if (page == 5) set_cursor(cursor + (e->value > 0 ? 1 : -1)); else select_track(sel + (e->value > 0 ? 1 : -1)); }
  } break;
  case VIBE_EV_PAD:
    if (e->down) { int len = PI(TP(sel, TP_LEN)), base = (len > 16 && cursor >= 16) ? 16 : 0, s = base + e->id; if (s < len) { toggle_step(sel, s); cursor = s; } }
    break;
  case VIBE_EV_NOTE:
    if (e->down) {
      set_param(G_KEY, (float)(e->id % 12));                      // the key follows what you play
      if (!running && !source) { send_cmd(C_AUD_ON, sel, e->id, (int)(e->value * 127.0f)); held_key = e->id; }
    } else if (e->id == held_key) { send_cmd(C_AUD_OFF, sel, e->id, 0); held_key = -1; }
    break;
  case VIBE_EV_PEDAL: if (e->down) send_cmd(C_RUN, 0, !running, 0); break;
  case VIBE_EV_CLOCK:
    if (e->value > 0.005f && e->value < 4.0f) { clk_period = e->value; if (!source || source == 2) { float u = PI(G_CLKIN) == 0 ? 1.0f : PI(G_CLKIN) == 1 ? 2.0f : 4.0f; vibe_tempo_set(60.0f / (e->value * 4.0f / u)); } }
    VIBE_RELEASE(); clk_count = clk_count + 1;
    break;
  case VIBE_EV_PARAM:
    if (e->id == G_TEMPO) vibe_tempo_set(e->value);
    if (e->id == G_KEY || e->id == G_SCALE) scale_to_host();
    if (e->id == G_SELECT) { sel = (int)e->value - 1; if (sel < 0) sel = 0; if (sel >= NT) sel = NT - 1; }
    dirty = 1;
    break;
  case VIBE_EV_SAVE: save_now(); break;
  case VIBE_EV_TOUCH:
    if (e->id == VIBE_TOUCH_DOWN && !help) {
      int x = VIBE_TOUCH_X(e), y = VIBE_TOUCH_Y(e);
      if (y >= 40 && y < 68) { int k = (x - 10) / 77; if (k >= 0 && k < 6) page = k; }
      else if (y >= LANE_Y && y < LANE_Y + NT * LANE_H) {
        int t = (y - LANE_Y) / LANE_H; select_track(t);
        if (page == 5 && x >= STEP_X) { int len = PI(TP(t, TP_LEN)), s = (x - STEP_X) * len / STEP_W; if (s >= 0 && s < len) { cursor = s; toggle_step(t, s); } }
      }
    }
    break;
  default: break;
  }
}

// ---- the display ----------------------------------------------------------------------------------------------------------
static const char *note_name(int n, char *buf)
{
  if (n < 0) { buf[0] = '-'; buf[1] = 0; return buf; }
  const char *k = KEYS[n % 12]; int i = 0; while (*k) buf[i++] = *k++;
  char o[8]; vg_itoa(n / 12 - 1, o); for (int j = 0; o[j]; j++) buf[i++] = o[j];
  buf[i] = 0; return buf;
}
static const char *value_text(int i, char *buf)
{
  const vibe_param *d = &PARAMS[i]; float v = P(i); int iv = PI(i);
  if (d->choices) { int k = iv - (int)d->min; return d->choices[k < 0 ? 0 : k >= d->steps ? d->steps - 1 : k]; }
  if (i % NTP == TP_LOW && i < NT * NTP) return note_name(iv, buf);
  if (i == TP(i / NTP, TP_LEVEL) && i < NT * NTP) { vg_itoa((int)(v * 100.0f + 0.5f), buf); }
  else vg_itoa(iv, buf);
  int k = 0; while (buf[k]) k++; const char *u = d->unit; if (u[0] && u[0] != 'B') { while (*u) buf[k++] = *u++; buf[k] = 0; }
  return buf;
}
static const char *const TABS[6] = { "RHYTHM", "NOTES", "OUT", "SOUND", "GLOBAL", "SEQ" };
static const char *const HELP[] = {
  "K1-K6 / TABS", "RHYTHM · NOTES · OUT · SOUND · GLOBAL · SEQ", "ENCODERS 1-4", "the four values on the page",
  "F1-F4 / A / DATA", "track A-D", "B", "the track's voice", "F5 / F6", "mute / new notes for the track",
  "PLAY · STOP · PEDAL", "run / stop on its own clock", "KEYS / MIDI NOTES", "set the key (stopped: play the track)",
  "PADS / TAP A STEP", "the track's steps (it becomes STEPS)", "OCT - / +", "the track an octave down / up",
  "SEQ: A, B, DATA", "step · its note · on / off", "HOME", "this overview" };
static int lit[16];

void vibe_on_draw(uint16_t *fb)
{
  (void)fb;
  char buf[24];
  if (help) { vg_controls("DROVER", HELP, sizeof HELP / sizeof HELP[0] / 2); return; }
  vg_clear(0x0E0D0C);
  // header
  vg_text("DROVER", 12, 9, VG_MED, 0xF3F1EE, VG_LEFT);
  const char *st = source == 1 ? "DAW / MIDI CLOCK" : source == 2 ? "CLK IN" : running ? "RUNNING" : "PLAY TO START";
  vg_text(st, 240, 6, VG_SMALL, source || running ? 0x4FB883 : 0x98928A, VG_CENTER);
  vg_text(vg_itoa((int)(vibe_tempo_get() + 0.5f), buf), 214, 21, VG_SMALL, 0xF3F1EE, VG_RIGHT);
  vg_text("BPM", 220, 21, VG_SMALL, 0x98928A, VG_LEFT);
  int k = PI(G_KEY), s = PI(G_SCALE);
  vg_text(SCALES[s < 0 ? 0 : s > 9 ? 9 : s], 468, 21, VG_SMALL, 0x98928A, VG_RIGHT);
  vg_text(KEYS[k < 0 ? 0 : k > 11 ? 11 : k], 468, 5, VG_BOLD, 0xFF5F1F, VG_RIGHT);
  // tabs
  for (int i = 0; i < 6; i++) {
    int x = 10 + i * 77;
    vg_round(x, 41, 74, 26, 4, page == i ? 0xF3F1EE : 0x221F1C);
    vg_text(TABS[i], x + 37, 47, VG_SMALL, page == i ? 0x0E0D0C : 0x98928A, VG_CENTER);
  }
  // the four lanes
  for (int t = 0; t < NT; t++) {
    int y = LANE_Y + t * LANE_H, len = PI(TP(t, TP_LEN)), mode = PI(TP(t, TP_MODE)), hits = PI(TP(t, TP_HITS)), rot = PI(TP(t, TP_ROT));
    int muted = PI(TP(t, TP_MUTE)), cs = cur_step[t];
    uint32_t col = TCOL[t];
    if (t == sel) vg_rect(4, y, 472, LANE_H - 2, 0x221F1C);
    vg_text(TRK[t], 12, y + 5, VG_BOLD, muted ? 0x5B4A3A : col, VG_LEFT);
    vg_text(note_name(cur_note[t], buf), 30, y + 8, VG_SMALL, muted ? 0x5B4A3A : 0xB8B2AA, VG_LEFT);
    if (PI(G_CV) == t + 1) vg_circle(64, y + 14, 3, 0x4FB883);   // this track plays CV + GATE
    float w = (float)STEP_W / (float)len;
    for (int i = 0; i < len; i++) {
      int x0 = STEP_X + (int)(i * w), x1 = STEP_X + (int)((i + 1) * w) - 2;
      int hit = is_hit(t, i, mode, len, hits, rot);
      int rg = PI(TP(t, TP_RANGE)); float hgt = rg > 1 ? (float)deg[t][i] / (float)(rg - 1) : 0.5f;
      uint32_t c = hit ? (muted ? 0x3A332C : vg_mix(0x2E2B27, col, 0.55f + 0.45f * hgt)) : 0x1C1A17;
      if (i == cs) c = hit && !muted ? 0xFFFFFF : 0x5B5650;
      int bh = hit ? 8 + (int)(hgt * (LANE_H - 14)) : 4;
      vg_rect(x0, y + LANE_H - 4 - bh, x1 - x0 < 1 ? 1 : x1 - x0, bh, c);
      if (page == 5 && t == sel && i == cursor) vg_frame(x0 - 1, y + 1, x1 - x0 + 2, LANE_H - 4, 1, 0xF3F1EE);
    }
  }
  // the four values (house layout: four columns over the soft keys)
  int y0 = 206;
  vg_rect(10, y0 - 4, 460, 1, 0x2E2B27);
  for (int c = 0; c < 4; c++) {
    int x = 10 + c * 115;
    const char *nm = 0, *val = 0; float t01 = 0; int bip = 0;
    if (page == 5) {
      static const char *const SN[4] = { "STEP", "NOTE", "ON / OFF", "MODE" };
      nm = SN[c]; int rg = PI(TP(sel, TP_RANGE));
      if (c == 0) { val = vg_itoa(cursor + 1, buf); t01 = (float)cursor / (float)(PI(TP(sel, TP_LEN)) - 1 + (PI(TP(sel, TP_LEN)) == 1)); }
      else if (c == 1) { val = note_name(scale_up(PI(TP(sel, TP_LOW)), deg[sel][cursor], PI(G_KEY), SCALE_MASK[PI(G_SCALE)]), buf); t01 = rg > 1 ? (float)deg[sel][cursor] / (float)(rg - 1) : 0; }
      else if (c == 2) { int on = is_hit(sel, cursor, PI(TP(sel, TP_MODE)), PI(TP(sel, TP_LEN)), PI(TP(sel, TP_HITS)), PI(TP(sel, TP_ROT))); val = on ? "ON" : "OFF"; t01 = (float)on; }
      else { val = MODES[PI(TP(sel, TP_MODE))]; t01 = 0; }
      if (c < 3) vibe_led_ring(VE_1 + c, t01, 0);
    } else {
      int p = page_param(page, c);
      if (p < 0) continue;
      const vibe_param *d = &PARAMS[p];
      nm = d->name + (p < NT * NTP ? 2 : 0); val = value_text(p, buf);
      t01 = (P(p) - d->min) / (d->max - d->min);
      vibe_led_ring(VE_1 + c, t01, bip);
    }
    vg_text(nm, x + 57, y0, VG_SMALL, 0x98928A, VG_CENTER);
    vg_text(val, x + 57, y0 + 18, VG_MED, page < 4 && page != 5 ? TCOL[sel] : 0xF3F1EE, VG_CENTER);
    vg_rect(x + 12, y0 + 52, 91, 4, 0x2E2B27); vg_rect(x + 12, y0 + 52, (int)(91.0f * (t01 < 0 ? 0 : t01 > 1 ? 1 : t01)), 4, page < 4 ? TCOL[sel] : 0xFF5F1F);
  }
  // soft keys
  for (int i = 0; i < 6; i++) {
    int x = i * 80, on = i < 4 ? i == sel : i == 4 ? PI(TP(sel, TP_MUTE)) : 0;
    uint32_t c = i < 4 ? TCOL[i] : 0x98928A;
    if (on) vg_round(x + 4, 286, 72, 30, 4, i < 4 ? c : 0xFF5F1F);
    const char *cap = i < 4 ? TRK[i] : i == 4 ? "MUTE" : "NEW";
    vg_text(cap, x + 40, 293, VG_BOLD, on ? 0x0E0D0C : (i < 4 && PI(TP(i, TP_MUTE)) ? 0x5B4A3A : c), VG_CENTER);
  }
  // pads: the selected track's steps (the half the cursor or the playhead is in)
  {
    int len = PI(TP(sel, TP_LEN)), mode = PI(TP(sel, TP_MODE)), cs = cur_step[sel];
    int base = len > 16 && ((cs >= 16) || (cs < 0 && cursor >= 16)) ? 16 : 0;
    for (int i = 0; i < 16; i++) {
      int st2 = base + i, want = st2 >= len ? 0 : st2 == cs ? 3 : is_hit(sel, st2, mode, len, PI(TP(sel, TP_HITS)), PI(TP(sel, TP_ROT))) ? 2 : 1;
      if (want != lit[i]) { lit[i] = want; vibe_led_pad(i, want == 3 ? 0xFFFFFF : TCOL[sel], want == 0 ? 0.0f : want == 1 ? 0.06f : want == 2 ? 0.6f : 1.0f); }
    }
  }
  vibe_led_button(VB_PLAY, 0x4FB883, running || source ? 1.0f : 0.0f);
  // FOCUS: what DATA + ENTER reach (ENTER held), in the order they are drawn
  vf_begin();
  for (int i = 0; i < 6; i++) vf_key(VB_K1 + i, 10 + i * 77, 41, 74, 26);
  for (int c = 0; c < 4; c++) vf_encoder(VE_1 + c, 10 + c * 115, y0, 115, 60);
  for (int i = 0; i < 6; i++) vf_key(VB_F1 + i, i * 80, 286, 80, 30);
  vf_end(0xFF5F1F);
  // keep the card up to date: 2 s after the last change (and always on VIBE_EV_SAVE)
  if (dirty) { if (++save_wait > 120) { save_now(); save_wait = 0; } } else save_wait = 0;
}
