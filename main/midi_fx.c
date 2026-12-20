#include "midi_fx.h"
#include "gs_config.h"
#include "usb_midi_dev.h"

#include <string.h>
#include "esp_attr.h"

// ============================================================================
// Feature #3: Scale Quantizer (12-bit pitch-class masks)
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
    // Find closest in-scale semitone (check ±1, ±2)
    for (int d = 1; d <= 3; d++) {
        if (mask & (1U << ((rel + d) % 12))) return note + d;
        if (mask & (1U << ((rel - d + 12) % 12))) return note - d;
    }
    return note;
}

// ============================================================================
// Feature #4: Built-in Tempo-Synced Guitar-Driven MIDI Arpeggiator
// ============================================================================
#define ARP_MAX_HELD 8

typedef struct {
    uint8_t  held_notes[ARP_MAX_HELD];
    uint8_t  held_vel;
    int      held_count;
    int8_t   sounding_note;
    float    phase_ms;
    int      step_idx;
    int      dir;            // +1 or -1 for UpDown
    uint32_t rng_state;
    bool     was_arp_en;
} arp_state_t;

static DRAM_ATTR arp_state_t s_arp = {
    .sounding_note = -1,
    .dir           = 1,
    .rng_state     = 0x12345678U,
};

static void arp_sort_held(void)
{
    for (int i = 1; i < s_arp.held_count; i++) {
        uint8_t k = s_arp.held_notes[i];
        int j = i - 1;
        while (j >= 0 && s_arp.held_notes[j] > k) {
            s_arp.held_notes[j + 1] = s_arp.held_notes[j];
            j--;
        }
        s_arp.held_notes[j + 1] = k;
    }
}

// ============================================================================
// One-Note Chord Generator (feeds directly into Surge XT OR the Arpeggiator!)
// ============================================================================
static int build_chord_notes(int root_note, uint8_t chord_mode, uint8_t out_notes[4])
{
    static const int8_t s_chords[9][4] = {
        { 0, -1, -1, -1 }, // 0: Off (Single note)
        { 0,  4,  7, -1 }, // 1: Major Triad
        { 0,  3,  7, -1 }, // 2: Minor Triad
        { 0,  7, 12, -1 }, // 3: Power Chord (1-5-8)
        { 0,  2,  7, -1 }, // 4: Sus2
        { 0,  5,  7, -1 }, // 5: Sus4
        { 0,  4,  7, 11 }, // 6: Major 7th
        { 0,  3,  7, 10 }, // 7: Minor 7th
        { 0,  4,  7, 10 }, // 8: Dominant 7th
    };

    if (chord_mode == 9) {
        // 9: Diatonic Smart Triad — builds the exact in-key 1-3-5 triad from active Scale Root + Scale Type!
        uint8_t root  = g_params.scale_root % 12;
        uint8_t stype = g_params.scale_type < 6 ? g_params.scale_type : 0;
        uint16_t mask = s_scale_masks[stype];

        // Snap root_note into the active scale first
        int base = root_note;
        int rel = ((base % 12) - (int)root + 12) % 12;
        if (!(mask & (1U << rel))) {
            for (int d = 1; d <= 3; d++) {
                if (mask & (1U << ((rel + d) % 12))) { base += d; break; }
                if (mask & (1U << ((rel - d + 12) % 12))) { base -= d; break; }
            }
        }
        out_notes[0] = (uint8_t)base;
        // Walk up 2 scale degrees for the diatonic 3rd, and 2 more for the diatonic 5th
        int cur = base;
        int count = 1;
        for (int voice = 0; voice < 2; voice++) {
            int steps = 0;
            while (steps < 2 && cur < 115) {
                cur++;
                int r = ((cur % 12) - (int)root + 12) % 12;
                if (mask & (1U << r)) steps++;
            }
            if (cur <= 115) out_notes[count++] = (uint8_t)cur;
        }
        return count;
    }

    if (chord_mode > 8) chord_mode = 0;
    int count = 0;
    for (int i = 0; i < 4; i++) {
        int8_t iv = s_chords[chord_mode][i];
        if (iv < 0) break;
        int n = root_note + (int)iv;
        if (n >= 12 && n <= 115) {
            out_notes[count++] = (uint8_t)n;
        }
    }
    return count;
}

// Track active chord notes per root so Note Off always cleanly releases every chord voice
typedef struct {
    int8_t  root_in;
    uint8_t count;
    uint8_t notes[4];
} active_chord_t;

#define MAX_ACTIVE_CHORDS 6
static DRAM_ATTR active_chord_t s_chords_active[MAX_ACTIVE_CHORDS];

static void arp_add_note(uint8_t note, uint8_t vel)
{
    s_arp.held_vel = vel;
    for (int i = 0; i < s_arp.held_count; i++) {
        if (s_arp.held_notes[i] == note) return;
    }
    if (s_arp.held_count < ARP_MAX_HELD) {
        bool was_empty = (s_arp.held_count == 0);
        s_arp.held_notes[s_arp.held_count++] = note;
        arp_sort_held();
        if (was_empty) {
            s_arp.step_idx = 0;
            s_arp.dir = 1;
            s_arp.phase_ms = 9999.0f; // Trigger first arp step immediately (0 ms latency!)
        }
    }
}

static void arp_remove_note(uint8_t ch, uint8_t note)
{
    if (g_params.sustain_hold) return;
    for (int i = 0; i < s_arp.held_count; i++) {
        if (s_arp.held_notes[i] == note) {
            for (int j = i; j < s_arp.held_count - 1; j++) {
                s_arp.held_notes[j] = s_arp.held_notes[j + 1];
            }
            s_arp.held_count--;
            break;
        }
    }
    if (s_arp.held_count == 0 && s_arp.sounding_note >= 0) {
        gs_midi_note_off(ch, (uint8_t)s_arp.sounding_note);
        s_arp.sounding_note = -1;
    }
}

void gs_fx_note_on(uint8_t ch, uint8_t note, uint8_t vel)
{
    int q = gs_scale_quantize((int)note);
    if (q < 12) q = 12;
    if (q > 115) q = 115;

    uint8_t cnotes[4];
    int ccount = build_chord_notes(q, g_params.chord_mode, cnotes);

    // Record exact chord voices so gs_fx_note_off releases all of them cleanly even if chord_mode changes
    int slot = -1;
    for (int i = 0; i < MAX_ACTIVE_CHORDS; i++) {
        if (s_chords_active[i].count == 0) { slot = i; break; }
    }
    if (slot < 0) slot = 0;
    s_chords_active[slot].root_in = (int8_t)note;
    s_chords_active[slot].count   = (uint8_t)ccount;
    for (int i = 0; i < ccount; i++) {
        s_chords_active[slot].notes[i] = cnotes[i];
    }

    if (!g_params.arp_en) {
        for (int i = 0; i < ccount; i++) {
            uint8_t v = (i == 0) ? vel : (uint8_t)((vel * 7) / 8);
            gs_midi_note_on(ch, cnotes[i], v);
        }
    } else {
        for (int i = 0; i < ccount; i++) {
            arp_add_note(cnotes[i], vel);
        }
    }
}

void gs_fx_note_off(uint8_t ch, uint8_t note)
{
    // Find tracked chord voices for this root note
    for (int s = 0; s < MAX_ACTIVE_CHORDS; s++) {
        if (s_chords_active[s].count > 0 && s_chords_active[s].root_in == (int8_t)note) {
            for (int i = 0; i < s_chords_active[s].count; i++) {
                uint8_t cn = s_chords_active[s].notes[i];
                if (!g_params.arp_en) {
                    gs_midi_note_off(ch, cn);
                } else {
                    arp_remove_note(ch, cn);
                }
            }
            s_chords_active[s].count = 0;
            return;
        }
    }

    // Fallback single-note release
    int q = gs_scale_quantize((int)note);
    if (q < 12) q = 12;
    if (q > 115) q = 115;
    if (!g_params.arp_en) {
        gs_midi_note_off(ch, (uint8_t)q);
    } else {
        arp_remove_note(ch, (uint8_t)q);
    }
}

void gs_fx_all_notes_off(uint8_t ch)
{
    if (s_arp.sounding_note >= 0) {
        gs_midi_note_off(ch, (uint8_t)s_arp.sounding_note);
        s_arp.sounding_note = -1;
    }
    s_arp.held_count = 0;
}

void gs_fx_tick_ms(uint8_t ch, float dt_ms)
{
    bool en = g_params.arp_en;
    if (!en) {
        if (s_arp.was_arp_en) {
            gs_fx_all_notes_off(ch);
            s_arp.was_arp_en = false;
        }
        return;
    }
    s_arp.was_arp_en = true;

    if (s_arp.held_count <= 0) {
        if (s_arp.sounding_note >= 0) {
            gs_midi_note_off(ch, (uint8_t)s_arp.sounding_note);
            s_arp.sounding_note = -1;
        }
        return;
    }

    uint8_t bpm = g_params.arp_bpm;
    if (bpm < 40) bpm = 40;
    if (bpm > 240) bpm = 240;
    // 1/8 note = 30000 / bpm ms; 1/16 note = 15000 / bpm ms
    float step_ms = (g_params.arp_div == 0) ? (30000.0f / (float)bpm) : (15000.0f / (float)bpm);

    s_arp.phase_ms += dt_ms;
    if (s_arp.phase_ms < step_ms) {
        // Gate off at 75% of step length for crisp staccato synth arps
        if (s_arp.sounding_note >= 0 && s_arp.phase_ms >= step_ms * 0.75f) {
            gs_midi_note_off(ch, (uint8_t)s_arp.sounding_note);
            s_arp.sounding_note = -1;
        }
        return;
    }
    s_arp.phase_ms = 0.0f;

    // Build expanded note list across 1 or 2 octaves
    uint8_t octs = (g_params.arp_octaves >= 2) ? 2 : 1;
    uint8_t pool[ARP_MAX_HELD * 2];
    int total = 0;
    for (int o = 0; o < octs; o++) {
        for (int i = 0; i < s_arp.held_count; i++) {
            int n = (int)s_arp.held_notes[i] + o * 12;
            if (n <= 115) pool[total++] = (uint8_t)n;
        }
    }
    if (total == 0) return;

    uint8_t pat = g_params.arp_pattern;
    int idx = s_arp.step_idx % total;
    if (pat == 1) {
        // Down
        idx = (total - 1) - (s_arp.step_idx % total);
        s_arp.step_idx = (s_arp.step_idx + 1) % total;
    } else if (pat == 2) {
        // Up-Down
        if (s_arp.step_idx >= total) s_arp.step_idx = total - 1;
        if (s_arp.step_idx < 0) s_arp.step_idx = 0;
        idx = s_arp.step_idx;
        if (total > 1) {
            s_arp.step_idx += s_arp.dir;
            if (s_arp.step_idx >= total - 1) s_arp.dir = -1;
            else if (s_arp.step_idx <= 0)   s_arp.dir =  1;
        }
    } else if (pat == 3) {
        // Random (xorshift32)
        uint32_t x = s_arp.rng_state;
        x ^= x << 13; x ^= x >> 17; x ^= x << 5;
        s_arp.rng_state = x;
        idx = (int)(x % (uint32_t)total);
    } else {
        // Up
        idx = s_arp.step_idx % total;
        s_arp.step_idx = (s_arp.step_idx + 1) % total;
    }

    if (s_arp.sounding_note >= 0) {
        gs_midi_note_off(ch, (uint8_t)s_arp.sounding_note);
    }
    uint8_t next_note = pool[idx];
    s_arp.sounding_note = (int8_t)next_note;
    gs_midi_note_on(ch, next_note, s_arp.held_vel > 20 ? s_arp.held_vel : 100);
}
