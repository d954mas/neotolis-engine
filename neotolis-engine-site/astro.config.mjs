import { defineConfig } from 'astro/config';
import sitemap from '@astrojs/sitemap';

export default defineConfig({
  site: 'https://engine.neotolis.dev',
  integrations: [sitemap()],
  devToolbar: { enabled: false }, // covers the bottom of the running examples
  vite: {
    server: {
      // Example covers and previews live next to the examples, outside this folder.
      fs: { allow: ['..'] },
      // CI adds the WASM builds on deploy; `npm run dev` runs the published ones.
      proxy: { '/wasm': { target: 'https://engine.neotolis.dev', changeOrigin: true } },
    },
  },
});
