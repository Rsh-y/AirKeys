import { defineConfig } from 'vite';
import preact from '@preact/preset-vite';
import { gzipSync } from 'node:zlib';
import { readFileSync, writeFileSync, mkdirSync, readdirSync, unlinkSync } from 'node:fs';
import { resolve } from 'node:path';

export default defineConfig({ plugins: [preact(), {
  name: 'airkeys-littlefs', closeBundle() {
    const out = resolve(__dirname, '../firmware/littlefs_image'); mkdirSync(resolve(out, 'assets'), { recursive: true });
    for (const dir of [out, resolve(out, 'assets')]) for (const file of readdirSync(dir)) if (file.endsWith('.gz')) unlinkSync(resolve(dir, file));
    const names = ['index.html', 'manifest.webmanifest', ...readdirSync(resolve(__dirname, 'dist/assets')).map(name => `assets/${name}`)];
    for (const name of names) {
      const path = resolve(__dirname, 'dist', name);
      const data = readFileSync(path); writeFileSync(resolve(out, `${name}.gz`), gzipSync(data, { level: 9 }));
    }
  }
}], build: { assetsInlineLimit: 4096, rollupOptions: { output: { entryFileNames: 'assets/[name]-[hash].js', chunkFileNames: 'assets/[name]-[hash].js', assetFileNames: 'assets/[name]-[hash][extname]' } } } });
