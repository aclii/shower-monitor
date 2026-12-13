import { readFile, writeFile, mkdir } from 'node:fs/promises';
import { dirname, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';
import { parseArgs } from 'node:util';
import { gzipSync } from 'node:zlib';
import { build } from 'vite';

const root = resolve(dirname(fileURLToPath(import.meta.url)), '..');
const { values } = parseArgs({ options: { 'out-dir': { type: 'string' } } });
const outDir = resolve(values['out-dir'] || resolve(root, 'dist'));
await build({
    root,
    configFile: resolve(root, 'vite.config.ts'),
    build: { outDir, emptyOutDir: true },
});

const html = await readFile(resolve(outDir, 'index.html'), 'utf8');
const [prefix, afterTheme, extraTheme] = html.split('__UI_THEME__');
if (afterTheme === undefined || extraTheme !== undefined)
    throw new Error('Expected exactly one theme marker');
const [middle, suffix, extraBootstrap] = afterTheme.split('__DEVICE_CONFIG__');
if (suffix === undefined || extraBootstrap !== undefined)
    throw new Error('Expected exactly one device bootstrap marker');
await mkdir(outDir, { recursive: true });
const assets = new Map([
    ['portal_prefix.html', Buffer.from(prefix)],
    ['portal_middle.html', Buffer.from(middle)],
    ['portal_suffix.html', Buffer.from(suffix)],
    ['app.js.gz', gzipSync(await readFile(resolve(outDir, 'app.js')), { level: 9 })],
    ['app.css.gz', gzipSync(await readFile(resolve(outDir, 'app.css')), { level: 9 })],
]);
const bytes = [...assets.values()].reduce((sum, data) => sum + data.length, 0);
const budget = 100 * 1024;
if (bytes > budget) throw new Error(`Portal assets use ${bytes} bytes; budget is ${budget} bytes`);
for (const [name, data] of assets) await writeFile(resolve(outDir, name), data);
await writeFile(
    resolve(outDir, 'manifest.json'),
    JSON.stringify(
        {
            bytes,
            budget,
            files: Object.fromEntries([...assets].map(([name, data]) => [name, data.length])),
        },
        null,
        2,
    ) + '\n',
);
console.log(`Embedded portal: ${bytes} bytes / ${budget} byte budget`);
