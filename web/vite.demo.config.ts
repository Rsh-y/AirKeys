import { defineConfig } from 'vite';
import preact from '@preact/preset-vite';
import { resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = fileURLToPath(new URL('.', import.meta.url));

export default defineConfig({
  root: resolve(here, 'demo'),
  base: './',
  plugins: [preact()],
  build: {
    outDir: resolve(here, '../docs/demo'),
    emptyOutDir: true,
  },
});
