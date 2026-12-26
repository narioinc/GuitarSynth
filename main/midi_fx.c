#include "midi_fx.h"
#include "gs_config.h"
#include "usb_midi_dev.h"

#include <string.h>
#include <stdatomic.h>
#include "esp_attr.h"
#include "esp_timer.h"

// ============================================================================
// Scale Quantizer (12-bit pitch-class masks)
// ============================================================================
static const uint16_t s_scale_masks[6] = {
    0b101010110101, // 0: Major (Ionian)        0,2,4,5,7,9,11
    0b010110101101, // 1: Natural Minor         0,2,3,5,7,8,10
    0b010010101001, // 2: Minor Pentatonic      0,3,5,7,10
    0b001010010101, // 3: Major Pentatonic      0,2,4,7,9
    0b011010101101, // 4: Dorian                0,2,3,5,7,9,10
    0b010110100011, // 5: Phrygian              0,1,3,5,7,8,10
};

int gs_scale_quantize(int note)
{
    if (!g_params.scale_en) return note;
    uint8_t root = g_params.scale_root % 12;
    uint8_t stype = g_params.scale_type < 6 ? g_params.scale_type : 0;
    uint16_t mask = s_scale_masks[stype];

    int rel = ((note % 12) - (int)root + 12) % 12;
    if (mask & (1U << rel)) {
        return note;
    }
    for (int d = 1; d <= 3; d++) {
        if (mask & (1U << ((rel + d) % 12))) return note + d;
        if (mask & (1U << ((rel - d + 12) % 12))) return note - d;
    }
    return note;
}

// ============================================================================
// MPE Voice Allocator (Member Channels 2..7 = 0-indexed 1..6) + Fretboard Split
// ============================================================================
static DRAM_ATTR uint8_t s_mpe_next_ch = 1;
static DRAM_ATTR uint8_t s_mpe_last_ch = 1;
static DRAM_ATTR int8_t  s_mpe_ch_for_note[128];
static DRAM_ATTR bool    s_mpe_was_en = false;

static void mpe_send_mcm_init(void)
{
    // Lower Zone MPE Configuration Message on Ch 1 (0): RPN 0,6 Data Entry MSB = 6 member channels (Ch 2..7)
    gs_midi_cc(0, 101, 0);
    gs_midi_cc(0, 100, 6);
    gs_midi_cc(0, 6,   6);
    gs_midi_cc(0, 38,  0);
}

uint8_t gs_fx_active_expr_ch(uint8_t base_ch)
{
    if (g_params.mpe_en) return s_mpe_last_ch;
    return base_ch & 0x0F;
}

static inline uint8_t resolve_note_ch_on(uint8_t base_ch, uint8_t note)
{
    if (g_params.mpe_en) {
        if (!s_mpe_was_en) {
            s_mpe_was_en = true;
            memset(s_mpe_ch_for_note, -1, sizeof(s_mpe_ch_for_note));
            mpe_send_mcm_init();
        }
        uint8_t ch = s_mpe_next_ch;
        s_mpe_next_ch = (s_mpe_next_ch >= 6) ? 1 : (uint8_t)(s_mpe_next_ch + 1);
        s_mpe_last_ch = ch;
        s_mpe_ch_for_note[note & 0x7F] = (int8_t)ch;
        gs_midi_pitch_bend(ch, 0); // Center bend on fresh MPE voice
        return ch;
    }
    s_mpe_was_en = false;
    if (g_params.split_en && note >= g_params.split_note) {
        return g_params.split_high_ch & 0x0F;
    }
    return base_ch & 0x0F;
}

static inline uint8_t resolve_note_ch_off(uint8_t base_ch, uint8_t note)
{
    int8_t mch = s_mpe_ch_for_note[note & 0x7F];
    if (mch >= 1 && mch <= 6) {
        s_mpe_ch_for_note[note & 0x7F] = -1;
        return (uint8_t)mch;
    }
    if (g_params.split_en && note >= g_params.split_note) {
        return g_params.split_high_ch & 0x0F;
    }
    return base_ch & 0x0F;
}

// ============================================================================
// Onboard 3-Track MIDI Micro-Looper with Mute & Undo (SRAM)
// ============================================================================
#define LOOPER_NUM_TRACKS 3
#define LOOPER_MAX_EV_TRK 256

typedef struct {
    float   time_ms;
    uint8_t ch;
    uint8_t note;
    uint8_t vel; // 0 = Note Off, >0 = Note On
} looper_ev_t;

typedef struct {
    looper_ev_t events[LOOPER_MAX_EV_TRK];
    int         count;
    int         undo_count;
    bool        active_notes[16][128];
} looper_track_t;

typedef struct {
    looper_track_t trk[LOOPER_NUM_TRACKS];
    uint8_t        state;        // 0=IDLE, 1=REC, 2=PLAY, 3=OVERDUB
    uint8_t        rec_track;    // 0..2 track currently recording/overdubbing
    float          pos_ms;
    float          loop_len_ms;
    uint8_t        prev_mute;
} looper_t;

static DRAM_ATTR looper_t s_looper = {0};
static atomic_int s_looper_pending_cmd = 0; // 1=REC/PLAY, 2=OVERDUB, 3=CLEAR, 4=UNDO

void gs_looper_cmd_rec_play(void) { atomic_store(&s_looper_pending_cmd, 1); }
void gs_looper_cmd_overdub(void)  { atomic_store(&s_looper_pending_cmd, 2); }
void gs_looper_cmd_clear(void)    { atomic_store(&s_looper_pending_cmd, 3); }
void gs_looper_cmd_undo(void)     { atomic_store(&s_looper_pending_cmd, 4); }

static void looper_release_track(int t)
{
    if (t < 0 || t >= LOOPER_NUM_TRACKS) return;
    for (int c = 0; c < 16; c++) {
        for (int n = 0; n < 128; n++) {
            if (s_looper.trk[t].active_notes[c][n]) {
                gs_midi_note_off((uint8_t)c, (uint8_t)n);
                s_looper.trk[t].active_notes[c][n] = false;
            }
        }
    }
}

static void looper_release_all_sounding(void)
{
    for (int t = 0; t < LOOPER_NUM_TRACKS; t++) looper_release_track(t);
}

static uint16_t looper_total_events(void)
{
    return (uint16_t)(s_looper.trk[0].count + s_looper.trk[1].count + s_looper.trk[2].count);
}

static void looper_record_event(uint8_t ch, uint8_t note, uint8_t vel)
{
    if (s_looper.state != 1 && s_looper.state != 3) return;
    int t = s_looper.rec_track;
    if (t < 0 || t >= LOOPER_NUM_TRACKS) return;
    looper_track_t *lt = &s_looper.trk[t];
    if (lt->count >= LOOPER_MAX_EV_TRK) return;
    looper_ev_t *ev = &lt->events[lt->count++];
    ev->time_ms = s_looper.pos_ms;
    ev->ch      = ch & 0x0F;
    ev->note    = note & 0x7F;
    ev->vel     = vel & 0x7F;
    g_telem.looper_events = looper_total_events();
}

static void emit_note_on(uint8_t base_ch, uint8_t note, uint8_t vel)
{
    uint8_t ch = resolve_note_ch_on(base_ch, note);
    gs_midi_note_on(ch, note, vel);
    looper_record_event(ch, note, vel);
}

static void emit_note_off(uint8_t base_ch, uint8_t note)
{
    uint8_t ch = resolve_note_ch_off(base_ch, note);
    gs_midi_note_off(ch, note);
    looper_record_event(ch, note, 0);
}

static void looper_tick(float dt_ms)
{
    int cmd = atomic_exchange(&s_looper_pending_cmd, 0);
    uint8_t bpm = g_params.arp_bpm;
    if (bpm < 40) bpm = 40;
    if (bpm > 240) bpm = 240;
    uint8_t bars = g_params.looper_bars;
    if (bars != 1 && bars != 2 && bars != 4 && bars != 8) bars = 2;
    uint8_t sel_t = g_params.looper_track % LOOPER_NUM_TRACKS;
    uint8_t mute_mask = g_params.looper_mute_mask & 0x07;

    // Immediately release sounding notes on any newly muted track
    uint8_t newly_muted = mute_mask & (uint8_t)(~s_looper.prev_mute);
    for (int t = 0; t < LOOPER_NUM_TRACKS; t++) {
        if (newly_muted & (1U << t)) looper_release_track(t);
    }
    s_looper.prev_mute = mute_mask;

    if (cmd == 3) {
        // CLEAR: clear active track; if active track already empty, clear all tracks
        if (s_looper.trk[sel_t].count > 0) {
            looper_release_track(sel_t);
            s_looper.trk[sel_t].count = 0;
            s_looper.trk[sel_t].undo_count = 0;
            if (looper_total_events() == 0) {
                s_looper.state = 0;
                s_looper.pos_ms = 0.0f;
            }
        } else {
            looper_release_all_sounding();
            for (int t = 0; t < LOOPER_NUM_TRACKS; t++) {
                s_looper.trk[t].count = 0;
                s_looper.trk[t].undo_count = 0;
            }
            s_looper.state  = 0;
            s_looper.pos_ms = 0.0f;
        }
        g_telem.looper_state  = s_looper.state;
        g_telem.looper_events = looper_total_events();
        return;
    } else if (cmd == 4) {
        // UNDO last overdub/recording pass on selected track
        looper_release_track(sel_t);
        s_looper.trk[sel_t].count = s_looper.trk[sel_t].undo_count;
        if (looper_total_events() == 0) {
            s_looper.state = 0;
            s_looper.pos_ms = 0.0f;
        } else if (s_looper.state == 1 || s_looper.state == 3) {
            s_looper.state = 2;
        }
        g_telem.looper_state  = s_looper.state;
        g_telem.looper_events = looper_total_events();
        return;
    } else if (cmd == 1) {
        // REC / PLAY toggle on selected track
        if (s_looper.state == 0) {
            s_looper.rec_track = sel_t;
            s_looper.trk[sel_t].undo_count = 0;
            s_looper.trk[sel_t].count      = 0;
            s_looper.pos_ms                = 0.0f;
            s_looper.loop_len_ms           = (float)bars * 4.0f * (60000.0f / (float)bpm);
            s_looper.state                 = 1; // REC
        } else if (s_looper.state == 1) {
            if (looper_total_events() > 0) {
                s_looper.pos_ms = 0.0f;
                s_looper.state  = 2; // PLAY
            } else {
                s_looper.state  = 0;
            }
        } else if (s_looper.state == 2 || s_looper.state == 3) {
            looper_release_all_sounding();
            s_looper.state = 0;
        }
        g_telem.looper_state  = s_looper.state;
        g_telem.looper_events = looper_total_events();
    } else if (cmd == 2) {
        // OVERDUB toggle on selected track
        if (s_looper.state == 2) {
            s_looper.rec_track = sel_t;
            s_looper.trk[sel_t].undo_count = s_looper.trk[sel_t].count;
            s_looper.state = 3; // OVERDUB
        } else if (s_looper.state == 3) {
            s_looper.state = 2; // Back to PLAY
        } else if (s_looper.state == 0 && looper_total_events() > 0) {
            s_looper.rec_track = sel_t;
            s_looper.trk[sel_t].undo_count = s_looper.trk[sel_t].count;
            s_looper.pos_ms = 0.0f;
            s_looper.state  = 3;
        }
        g_telem.looper_state = s_looper.state;
    }

    if (s_looper.state == 0) return;

    float prev_pos = s_looper.pos_ms;
    float next_pos = prev_pos + dt_ms;
    bool wrapped = false;
    if (next_pos >= s_looper.loop_len_ms) {
        next_pos -= s_looper.loop_len_ms;
        wrapped = true;
        if (s_looper.state == 1) {
            s_looper.state = (looper_total_events() > 0) ? 2 : 0;
            g_telem.looper_state = s_looper.state;
            if (s_looper.state == 0) return;
        }
    }
    s_looper.pos_ms = next_pos;

    // Replay all unmuted tracks during PLAY (2) or OVERDUB (3)
    if (s_looper.state == 2 || s_looper.state == 3) {
        for (int t = 0; t < LOOPER_NUM_TRACKS; t++) {
            if (mute_mask & (1U << t)) continue;
            looper_track_t *lt = &s_looper.trk[t];
            for (int i = 0; i < lt->count; i++) {
                const looper_ev_t *ev = &lt->events[i];
                bool hit = (!wrapped) ? (ev->time_ms >= prev_pos && ev->time_ms < next_pos)
                                      : (ev->time_ms >= prev_pos || ev->time_ms < next_pos);
                if (hit) {
                    if (ev->vel > 0) {
                        gs_midi_note_on(ev->ch, ev->note, ev->vel);
                        lt->active_notes[ev->ch][ev->note] = true;
                    } else {
                        gs_midi_note_off(ev->ch, ev->note);
                        lt->active_notes[ev->ch][ev->note] = false;
                    }
                }
            }
        }
    }
}

// ============================================================================
// External USB MIDI Clock Sync (24 PPQN: 0xF8, Start 0xFA, Stop 0xFC)
// ============================================================================
static atomic_uint s_ext_clk_ticks = 0;
static atomic_bool s_ext_clk_reset = false;
static int64_t     s_last_clk_us   = 0;
static float       s_clk_us_ema    = 0.0f;

void gs_fx_ext_clock_tick(void)
{
    int64_t now = esp_timer_get_time();
    if (s_last_clk_us > 0) {
        int64_t dt = now - s_last_clk_us;
        if (dt > 5000 && dt < 100000) {
            if (s_clk_us_ema < 1.0f) s_clk_us_ema = (float)dt;
            else s_clk_us_ema = 0.85f * s_clk_us_ema + 0.15f * (float)dt;
            float bpm = 2500000.0f / s_clk_us_ema;
            if (bpm < 40.0f) bpm = 40.0f;
            if (bpm > 240.0f) bpm = 240.0f;
            g_telem.ext_clk_bpm = (uint8_t)(bpm + 0.5f);
        }
    }
    s_last_clk_us = now;
    atomic_fetch_add_explicit(&s_ext_clk_ticks, 1, memory_order_release);
}

void gs_fx_ext_clock_start(void) { atomic_store_explicit(&s_ext_clk_reset, true, memory_order_release); }
void gs_fx_ext_clock_stop(void)  { g_telem.ext_clk_bpm = 0; }

// ============================================================================
// One-Note Chord Generator + Voicing / Inversion Spread
// ============================================================================
static int build_chord_notes(int root_note, uint8_t chord_mode, uint8_t voicing, uint8_t out_notes[4])
{
    static const int8_t s_chords[9][4] = {
        { 0, -1, -1, -1 }, { 0,  4,  7, -1 }, { 0,  3,  7, -1 },
        { 0,  7, 12, -1 }, { 0,  2,  7, -1 }, { 0,  5,  7, -1 },
        { 0,  4,  7, 11 }, { 0,  3,  7, 10 }, { 0,  4,  7, 10 },
    };

    int count = 0;
    if (chord_mode == 9) {
        uint8_t root  = g_params.scale_root % 12;
        uint8_t stype = g_params.scale_type < 6 ? g_params.scale_type : 0;
        uint16_t mask = s_scale_masks[stype];

        int base = root_note;
        int rel = ((base % 12) - (int)root + 12) % 12;
        if (!(mask & (1U << rel))) {
            for (int d = 1; d <= 3; d++) {
                if (mask & (1U << ((rel + d) % 12))) { base += d; break; }
                if (mask & (1U << ((rel - d + 12) % 12))) { base -= d; break; }
            }
        }
        out_notes[count++] = (uint8_t)base;
        int cur = base;
        for (int voice = 0; voice < 2; voice++) {
            int steps = 0;
            while (steps < 2 && cur < 115) {
                cur++;
                int r = ((cur % 12) - (int)root + 12) % 12;
                if (mask & (1U << r)) steps++;
            }
            if (cur <= 115) out_notes[count++] = (uint8_t)cur;
        }
    } else {
        if (chord_mode > 8) chord_mode = 0;
        for (int i = 0; i < 4; i++) {
            int8_t iv = s_chords[chord_mode][i];
            if (iv < 0) break;
            int n = root_note + (int)iv;
            if (n >= 12 && n <= 115) out_notes[count++] = (uint8_t)n;
        }
    }

    if (count >= 3 && voicing > 0) {
        if (voicing == 1) {
            if (out_notes[0] + 12 <= 115) out_notes[0] += 12;
        } else if (voicing == 2) {
            if (out_notes[0] + 12 <= 115) out_notes[0] += 12;
            if (out_notes[1] + 12 <= 115) out_notes[1] += 12;
        } else if (voicing == 3) {
            int drop_idx = count - 2;
            if (out_notes[drop_idx] >= 24) out_notes[drop_idx] -= 12;
        } else if (voicing == 4) {
            if (out_notes[1] + 12 <= 115) out_notes[1] += 12;
        }
    }
    return count;
}

typedef struct {
    int8_t  root_in;
    uint8_t count;
    uint8_t notes[4];
} active_chord_t;

#define MAX_ACTIVE_CHORDS 6
static DRAM_ATTR active_chord_t s_chords_active[MAX_ACTIVE_CHORDS];

// ============================================================================
// 12-Pattern Arpeggiator + Custom 16-Step Guitar-Driven Sequencer
// ============================================================================
#define ARP_MAX_HELD 8

typedef struct {
    uint8_t  held_sorted[ARP_MAX_HELD];
    uint8_t  held_order[ARP_MAX_HELD];
    uint8_t  held_vel;
    int      held_count;
    uint8_t  sounding[ARP_MAX_HELD];
    int      sounding_count;
    float    phase_ms;
    float    cur_step_ms;
    int      step_idx;
    int      step_parity;
    int      dir;
    bool     ratchet_armed;
    bool     ratchet_fired;
    bool     strum_done;
    uint32_t ext_tick_accum;
    uint32_t rng_state;
    bool     was_runner_en;
} arp_state_t;

static DRAM_ATTR arp_state_t s_arp = {
    .dir       = 1,
    .rng_state = 0x12345678U,
};

static inline uint32_t arp_rand(void)
{
    uint32_t x = s_arp.rng_state;
    x ^= x << 13; x ^= x >> 17; x ^= x << 5;
    s_arp.rng_state = x;
    return x;
}

static void arp_release_sounding(uint8_t ch)
{
    for (int i = 0; i < s_arp.sounding_count; i++) {
        emit_note_off(ch, s_arp.sounding[i]);
    }
    s_arp.sounding_count = 0;
}

static void arp_sort_held(void)
{
    for (int i = 1; i < s_arp.held_count; i++) {
        uint8_t k = s_arp.held_sorted[i];
        int j = i - 1;
        while (j >= 0 && s_arp.held_sorted[j] > k) {
            s_arp.held_sorted[j + 1] = s_arp.held_sorted[j];
            j--;
        }
        s_arp.held_sorted[j + 1] = k;
    }
}

static void arp_add_note(uint8_t note, uint8_t vel)
{
    s_arp.held_vel = vel;
    for (int i = 0; i < s_arp.held_count; i++) {
        if (s_arp.held_sorted[i] == note) return;
    }
    if (s_arp.held_count < ARP_MAX_HELD) {
        bool was_empty = (s_arp.held_count == 0);
        s_arp.held_sorted[s_arp.held_count] = note;
        s_arp.held_order[s_arp.held_count]  = note;
        s_arp.held_count++;
        arp_sort_held();
        if (was_empty) {
            s_arp.step_idx    = 0;
            s_arp.step_parity = 0;
            s_arp.dir         = 1;
            s_arp.strum_done  = false;
            s_arp.phase_ms    = 9999.0f;
        }
    }
}

static void arp_remove_note(uint8_t ch, uint8_t note)
{
    if (g_params.sustain_hold) return;
    for (int i = 0; i < s_arp.held_count; i++) {
        if (s_arp.held_sorted[i] == note) {
            for (int j = i; j < s_arp.held_count - 1; j++) s_arp.held_sorted[j] = s_arp.held_sorted[j + 1];
            break;
        }
    }
    for (int i = 0; i < s_arp.held_count; i++) {
        if (s_arp.held_order[i] == note) {
            for (int j = i; j < s_arp.held_count - 1; j++) s_arp.held_order[j] = s_arp.held_order[j + 1];
            s_arp.held_count--;
            break;
        }
    }
    if (s_arp.held_count <= 0) {
        s_arp.held_count = 0;
        arp_release_sounding(ch);
    }
}

void gs_fx_note_on(uint8_t ch, uint8_t note, uint8_t vel)
{
    int q = gs_scale_quantize((int)note);
    if (q < 12) q = 12;
    if (q > 115) q = 115;

    bool runner_en = g_params.arp_en || g_params.seq_en;
    uint8_t cnotes[4];
    int ccount = g_params.seq_en ? 1 : build_chord_notes(q, g_params.chord_mode, g_params.chord_voicing, cnotes);
    if (g_params.seq_en) cnotes[0] = (uint8_t)q;

    int slot = -1;
    for (int i = 0; i < MAX_ACTIVE_CHORDS; i++) {
        if (s_chords_active[i].count == 0) { slot = i; break; }
    }
    if (slot < 0) slot = 0;
    s_chords_active[slot].root_in = (int8_t)note;
    s_chords_active[slot].count   = (uint8_t)ccount;
    for (int i = 0; i < ccount; i++) s_chords_active[slot].notes[i] = cnotes[i];

    if (!runner_en) {
        for (int i = 0; i < ccount; i++) {
            uint8_t v = (i == 0) ? vel : (uint8_t)((vel * 7) / 8);
            emit_note_on(ch, cnotes[i], v);
        }
    } else {
        for (int i = 0; i < ccount; i++) arp_add_note(cnotes[i], vel);
    }
}

void gs_fx_note_off(uint8_t ch, uint8_t note)
{
    bool runner_en = g_params.arp_en || g_params.seq_en;
    for (int s = 0; s < MAX_ACTIVE_CHORDS; s++) {
        if (s_chords_active[s].count > 0 && s_chords_active[s].root_in == (int8_t)note) {
            for (int i = 0; i < s_chords_active[s].count; i++) {
                uint8_t cn = s_chords_active[s].notes[i];
                if (!runner_en) emit_note_off(ch, cn);
                else arp_remove_note(ch, cn);
            }
            s_chords_active[s].count = 0;
            return;
        }
    }

    int q = gs_scale_quantize((int)note);
    if (q < 12) q = 12;
    if (q > 115) q = 115;
    if (!runner_en) emit_note_off(ch, (uint8_t)q);
    else arp_remove_note(ch, (uint8_t)q);
}

void gs_fx_all_notes_off(uint8_t ch)
{
    arp_release_sounding(ch);
    s_arp.held_count = 0;
    for (int i = 0; i < MAX_ACTIVE_CHORDS; i++) s_chords_active[i].count = 0;
    looper_release_all_sounding();
    for (uint8_t c = 0; c < 8; c++) {
        gs_midi_cc(c, 123, 0);
    }
}

// ============================================================================
// Main 1 ms / 0.5 ms Real-Time FX Tick (Core 1)
// ============================================================================
void gs_fx_tick_ms(uint8_t ch, float dt_ms)
{
    // 1. Always tick the Onboard 3-Track MIDI Micro-Looper
    looper_tick(dt_ms);

    // 2. Arpeggiator / Custom 16-Step Sequencer
    bool runner_en = g_params.arp_en || g_params.seq_en;
    if (!runner_en) {
        if (s_arp.was_runner_en) {
            arp_release_sounding(ch);
            s_arp.held_count = 0;
            s_arp.was_runner_en = false;
        }
        return;
    }
    s_arp.was_runner_en = true;

    if (s_arp.held_count <= 0) {
        if (s_arp.sounding_count > 0) arp_release_sounding(ch);
        return;
    }

    uint8_t pat = g_params.arp_pattern;

    // Pattern 11: One-Shot Strum / Harp Roll (Arp mode only)
    if (!g_params.seq_en && pat == 11) {
        if (s_arp.strum_done) return;
        s_arp.phase_ms += dt_ms;
        if (s_arp.phase_ms >= 28.0f) {
            s_arp.phase_ms = 0.0f;
            if (s_arp.step_idx < s_arp.held_count) {
                uint8_t n = s_arp.held_sorted[s_arp.step_idx++];
                uint8_t v = s_arp.held_vel > 20 ? s_arp.held_vel : 100;
                emit_note_on(ch, n, v);
                if (s_arp.sounding_count < ARP_MAX_HELD) s_arp.sounding[s_arp.sounding_count++] = n;
            }
            if (s_arp.step_idx >= s_arp.held_count) s_arp.strum_done = true;
        }
        return;
    }

    uint8_t bpm = g_params.arp_bpm;
    if (g_params.arp_ext_clk_en && g_telem.ext_clk_bpm >= 40) bpm = g_telem.ext_clk_bpm;
    if (bpm < 40) bpm = 40;
    if (bpm > 240) bpm = 240;

    float base_step_ms = (g_params.arp_div == 0) ? (30000.0f / (float)bpm) : (15000.0f / (float)bpm);
    uint8_t swing = g_params.arp_swing;
    if (swing < 50) swing = 50;
    if (swing > 75) swing = 75;
    float swing_ratio = (s_arp.step_parity == 0) ? (2.0f * (float)swing / 100.0f)
                                                 : (2.0f * (float)(100 - swing) / 100.0f);
    float step_ms = base_step_ms * swing_ratio;
    s_arp.cur_step_ms = step_ms;

    uint8_t gate_pct = g_params.arp_gate_pct;
    if (gate_pct < 20) gate_pct = 20;
    if (gate_pct > 100) gate_pct = 100;

    bool step_trigger = false;
    s_arp.phase_ms += dt_ms;

    if (g_params.arp_ext_clk_en && g_telem.ext_clk_bpm >= 40) {
        if (atomic_exchange(&s_ext_clk_reset, false)) {
            s_arp.step_idx = 0;
            s_arp.ext_tick_accum = 0;
        }
        uint32_t ticks = atomic_exchange(&s_ext_clk_ticks, 0);
        s_arp.ext_tick_accum += ticks;
        uint32_t ticks_per_step = (g_params.arp_div == 0) ? 12U : 6U;
        if (s_arp.ext_tick_accum >= ticks_per_step || s_arp.phase_ms >= 9000.0f) {
            s_arp.ext_tick_accum = (s_arp.ext_tick_accum >= ticks_per_step) ? (s_arp.ext_tick_accum - ticks_per_step) : 0;
            step_trigger = true;
        }
    } else {
        atomic_exchange(&s_ext_clk_ticks, 0);
        if (s_arp.phase_ms >= step_ms) step_trigger = true;
    }

    if (!step_trigger) {
        if (s_arp.ratchet_armed && !s_arp.ratchet_fired && s_arp.phase_ms >= step_ms * 0.5f && s_arp.sounding_count > 0) {
            s_arp.ratchet_fired = true;
            uint8_t rn = s_arp.sounding[0];
            emit_note_off(ch, rn);
            emit_note_on(ch, rn, (uint8_t)((s_arp.held_vel > 30 ? s_arp.held_vel : 100) * 4 / 5));
        }
        if (gate_pct < 100 && s_arp.sounding_count > 0 && s_arp.phase_ms >= step_ms * ((float)gate_pct / 100.0f)) {
            arp_release_sounding(ch);
        }
        return;
    }

    s_arp.phase_ms = 0.0f;
    s_arp.step_parity ^= 1;
    s_arp.ratchet_armed = false;
    s_arp.ratchet_fired = false;

    // ========================================================================
    // Custom 16-Step Guitar-Driven Sequencer (takes priority when seq_en == true)
    // ========================================================================
    if (g_params.seq_en) {
        int step = s_arp.step_idx & 15;
        s_arp.step_idx = (step + 1) & 15;
        g_telem.seq_cur_step = (uint8_t)step;

        arp_release_sounding(ch);
        if ((g_params.seq_gate_mask & (1U << step)) == 0) return;

        int root = (int)s_arp.held_order[s_arp.held_count - 1]; // Latest plucked guitar root
        int note = gs_scale_quantize(root + (int)g_params.seq_offsets[step]);
        if (note < 12) note = 12;
        if (note > 115) note = 115;
        uint8_t vel = (g_params.seq_accent_mask & (1U << step)) ? 127 : 92;

        s_arp.sounding[0]    = (uint8_t)note;
        s_arp.sounding_count = 1;
        emit_note_on(ch, (uint8_t)note, vel);
        return;
    }

    // Pattern 9: Chord Pulse (Trance Gate)
    if (pat == 9) {
        arp_release_sounding(ch);
        uint8_t v = s_arp.held_vel > 20 ? s_arp.held_vel : 100;
        for (int i = 0; i < s_arp.held_count && s_arp.sounding_count < ARP_MAX_HELD; i++) {
            uint8_t n = s_arp.held_sorted[i];
            emit_note_on(ch, n, v);
            s_arp.sounding[s_arp.sounding_count++] = n;
        }
        return;
    }

    // Pattern 10: Euclidean Rhythm Gate (5/16)
    if (pat == 10) {
        static const uint16_t k_euclid_5_16 = 0b0001001001001001;
        bool hit = (k_euclid_5_16 & (1U << (s_arp.step_idx & 15))) != 0;
        if (!hit) {
            arp_release_sounding(ch);
            s_arp.step_idx++;
            return;
        }
    }

    uint8_t octs = (g_params.arp_octaves >= 2) ? 2 : 1;
    const uint8_t *src = (pat == 8) ? s_arp.held_order : s_arp.held_sorted;
    uint8_t pool[ARP_MAX_HELD * 2];
    int total = 0;
    for (int o = 0; o < octs; o++) {
        for (int i = 0; i < s_arp.held_count; i++) {
            int n = (int)src[i] + o * 12;
            if (n <= 115) pool[total++] = (uint8_t)n;
        }
    }
    if (total == 0) return;

    int idx = 0;
    switch (pat) {
        case 1:
            idx = (total - 1) - (s_arp.step_idx % total);
            s_arp.step_idx = (s_arp.step_idx + 1) % total;
            break;
        case 2:
            if (s_arp.step_idx >= total) s_arp.step_idx = total - 1;
            if (s_arp.step_idx < 0) s_arp.step_idx = 0;
            idx = s_arp.step_idx;
            if (total > 1) {
                s_arp.step_idx += s_arp.dir;
                if (s_arp.step_idx >= total) { s_arp.step_idx = total - 1; s_arp.dir = -1; }
                else if (s_arp.step_idx < 0) { s_arp.step_idx = 0;         s_arp.dir =  1; }
            }
            break;
        case 3:
            idx = (int)(arp_rand() % (uint32_t)total);
            break;
        case 4:
            if (s_arp.step_idx >= total) s_arp.step_idx = total - 1;
            if (s_arp.step_idx < 0) s_arp.step_idx = 0;
            idx = s_arp.step_idx;
            if (total > 1) {
                s_arp.step_idx += s_arp.dir;
                if (s_arp.step_idx >= total - 1) s_arp.dir = -1;
                else if (s_arp.step_idx <= 0)    s_arp.dir =  1;
            }
            break;
        case 5: {
            int k = s_arp.step_idx % total;
            idx = (k & 1) ? (total - 1 - (k >> 1)) : (k >> 1);
            s_arp.step_idx = (s_arp.step_idx + 1) % total;
            break;
        }
        case 6: {
            int k = s_arp.step_idx % total;
            int mid = total / 2;
            int off = (k + 1) / 2;
            idx = (k == 0) ? mid : ((k & 1) ? (mid - off) : (mid + off));
            if (idx < 0) idx = 0;
            if (idx >= total) idx = total - 1;
            s_arp.step_idx = (s_arp.step_idx + 1) % total;
            break;
        }
        case 7: {
            int cycle = (total > 1) ? ((total - 1) * 2) : 1;
            int k = s_arp.step_idx % cycle;
            idx = (k & 1) ? (1 + (k >> 1)) : 0;
            if (idx >= total) idx = 0;
            s_arp.step_idx = (s_arp.step_idx + 1) % cycle;
            break;
        }
        default:
            idx = s_arp.step_idx % total;
            s_arp.step_idx++;
            break;
    }

    arp_release_sounding(ch);
    uint8_t next_note = pool[idx];
    uint8_t vel = s_arp.held_vel > 20 ? s_arp.held_vel : 100;

    if (g_params.arp_ratchet_en) {
        uint32_t r = arp_rand();
        if ((r & 0x0F) == 0) return;
        if ((r & 0x07) == 1) s_arp.ratchet_armed = true;
        int dv = (int)((r >> 8) % 21) - 10;
        int nv = (int)vel + dv;
        if (nv < 35) nv = 35;
        if (nv > 127) nv = 127;
        vel = (uint8_t)nv;
    }

    s_arp.sounding[0]    = next_note;
    s_arp.sounding_count = 1;
    emit_note_on(ch, next_note, vel);
}
