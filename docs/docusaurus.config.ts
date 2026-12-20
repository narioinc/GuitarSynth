import {themes as prismThemes} from 'prism-react-renderer';
import type {Config} from '@docusaurus/types';
import type * as Preset from '@docusaurus/preset-classic';

const config: Config = {
  title: 'GuitarSynth ESP32-P4',
  tagline: 'Ultra-Low-Latency (< 4 ms) PIE-SIMD Guitar-to-MIDI Synthesizer Controller',
  favicon: 'img/favicon.ico',

  url: 'https://narioinc.github.io',
  baseUrl: '/GuitarSynth/',

  organizationName: 'narioinc',
  projectName: 'GuitarSynth',

  onBrokenLinks: 'throw',
  markdown: {
    hooks: {
      onBrokenMarkdownLinks: 'warn',
    },
  },

  i18n: {
    defaultLocale: 'en',
    locales: ['en'],
  },

  presets: [
    [
      'classic',
      {
        docs: {
          sidebarPath: './sidebars.ts',
          routeBasePath: '/',
          editUrl: 'https://github.com/narioinc/GuitarSynth/tree/main/docs/',
        },
        blog: false,
        theme: {
          customCss: './src/css/custom.css',
        },
      } satisfies Preset.Options,
    ],
  ],

  themeConfig: {
    colorMode: {
      defaultMode: 'dark',
      respectPrefersColorScheme: true,
    },
    navbar: {
      title: 'GuitarSynth ESP32-P4',
      items: [
        {
          type: 'docSidebar',
          sidebarId: 'docsSidebar',
          position: 'left',
          label: 'Documentation',
        },
        {
          to: '/web-app/overview',
          label: 'Web App',
          position: 'left',
        },
        {
          to: '/features/pitch-detection/expressive-mode',
          label: 'Features',
          position: 'left',
        },
        {
          href: 'https://github.com/narioinc/GuitarSynth',
          label: 'GitHub',
          position: 'right',
        },
      ],
    },
    footer: {
      style: 'dark',
      links: [
        {
          title: 'Getting Started',
          items: [
            {label: 'Introduction', to: '/'},
            {label: 'Hardware & Wiring', to: '/getting-started/hardware-wiring'},
            {label: 'Installation & Flashing', to: '/getting-started/installation'},
            {label: 'Quick Start', to: '/getting-started/quick-start'},
          ],
        },
        {
          title: 'Integrations',
          items: [
            {label: 'NUX Mighty Plug Pro', to: '/audio-interfaces/nux-mighty-plug-pro'},
            {label: 'Other USB Interfaces', to: '/audio-interfaces/other-interfaces'},
            {label: 'Surge XT Setup', to: '/synth-apps/surge-xt'},
            {label: 'Web App (guitarsynth.local)', to: '/web-app/overview'},
          ],
        },
        {
          title: 'Project',
          items: [
            {label: 'GitHub Repository', href: 'https://github.com/narioinc/GuitarSynth'},
            {label: 'Roadmap & Ideas', to: '/roadmap'},
          ],
        },
      ],
      copyright: `Copyright © ${new Date().getFullYear()} GuitarSynth ESP32-P4 Project. Built with Docusaurus.`,
    },
    prism: {
      theme: prismThemes.github,
      darkTheme: prismThemes.dracula,
      additionalLanguages: ['bash', 'c', 'json'],
    },
  } satisfies Preset.ThemeConfig,
};

export default config;
