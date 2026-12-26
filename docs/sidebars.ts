import type {SidebarsConfig} from '@docusaurus/plugin-content-docs';

const sidebars: SidebarsConfig = {
  docsSidebar: [
    'intro',
    {
      type: 'category',
      label: 'Getting Started',
      collapsed: false,
      items: [
        'getting-started/hardware-wiring',
        'getting-started/installation',
        'getting-started/quick-start',
      ],
    },
    {
      type: 'category',
      label: 'Audio Interfaces',
      items: [
        'audio-interfaces/other-interfaces',
        'audio-interfaces/nux-mighty-plug-pro',
      ],
    },
    {
      type: 'category',
      label: 'Synth Apps & DAWs',
      items: [
        'synth-apps/surge-xt',
        'synth-apps/vital-and-free-synths',
        'synth-apps/daws-and-hardware',
      ],
    },
    {
      type: 'category',
      label: 'Web App (guitarsynth.local)',
      items: [
        'web-app/overview',
        'web-app/wifi-and-ota',
        'web-app/workflows-and-recipes',
      ],
    },
    {
      type: 'category',
      label: 'Feature: Pitch & Polyphonic Detection',
      items: [
        'features/pitch-detection/expressive-mode',
        'features/pitch-detection/chromatic-mode',
        'features/pitch-detection/polyphonic-mode',
        'features/pitch-detection/subhop-and-bass-guard',
      ],
    },
    {
      type: 'category',
      label: 'Feature: One-Note Chord Generator',
      items: [
        'features/chord-generator/chord-modes',
        'features/chord-generator/diatonic-smart-triads',
      ],
    },
    {
      type: 'category',
      label: 'Feature: Guitar-Driven Arpeggiator',
      items: [
        'features/arpeggiator/arp-engine',
        'features/arpeggiator/arp-with-chords-and-hold',
        'features/arpeggiator/step-sequencer',
      ],
    },
    {
      type: 'category',
      label: 'Feature: Scale Quantizer & Harmony',
      items: [
        'features/scale-and-harmony/scale-quantizer',
        'features/scale-and-harmony/harmony-and-transpose',
        'features/scale-and-harmony/fretboard-split',
      ],
    },
    {
      type: 'category',
      label: 'Feature: Expression & Dynamics',
      items: [
        'features/expression/mpe-and-legato',
        'features/expression/timbre-expression',
        'features/expression/velocity-and-sustain',
      ],
    },
    {
      type: 'category',
      label: 'Feature: Noise Floor & Signal Conditioning',
      items: [
        'features/conditioning/noise-gate-and-autocal',
        'features/conditioning/hum-notch-filter',
      ],
    },
    {
      type: 'category',
      label: 'Feature: Presets & MIDI Control',
      items: [
        'features/presets/preset-bank',
        'features/presets/looper-and-footswitch',
        'features/presets/wireless-midi',
      ],
    },
    {
      type: 'category',
      label: 'Engine Architecture & R&D',
      items: [
        'architecture/extreme-optimizations',
        'roadmap',
      ],
    },
  ],
};

export default sidebars;
