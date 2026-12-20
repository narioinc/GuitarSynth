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

void gs_fx_note_on(uint8_t ch, uint8_t note, uint8_t vel)
{
    int q = gs_scale_quantize((int)note);
    if (q < 12) q = 12;
    if (q > 115) q = 115;
    note = (uint8_t)q;

    if (!g_params.arp_en) {
        gs_midi_note_on(ch, note, vel);
        return;
    }

    // Add to arp held pool (avoid duplicates)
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

void gs_fx_note_off(uint8_t ch, uint8_t note)
{
    int q = gs_scale_quantize((int)note);
    if (q < 12) q = 12;
    if (q > 115) q = 115;
    note = (uint8_t)q;

    if (!g_params.arp_en) {
        gs_midi_note_off(ch, note);
        return;
    }

    // If Sustain Hold is active, keep arpeggiating the frozen chord!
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
