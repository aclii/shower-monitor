import { defineConfig } from 'vite';
import { svelte } from '@sveltejs/vite-plugin-svelte';

const target = process.env.SHOWER_DEVICE_URL;

export default defineConfig({
    plugins: [svelte()],
    server: {
        host: '127.0.0.1',
        proxy: target ? { '/api': target } : undefined,
    },
    build: {
        assetsInlineLimit: 0,
        cssCodeSplit: false,
        rolldownOptions: {
            output: { entryFileNames: 'app.js', assetFileNames: 'app.[ext]' },
        },
    },
});
