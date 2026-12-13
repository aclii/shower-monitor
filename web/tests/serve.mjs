import { createServer } from 'node:http';
import { readFile } from 'node:fs/promises';
import { resolve } from 'node:path';

// Serve the production assets with the same theme/bootstrap boundaries as C.
const directory = resolve('dist');
const files = Object.fromEntries(
    await Promise.all(
        [
            'portal_prefix.html',
            'portal_middle.html',
            'portal_suffix.html',
            'app.js.gz',
            'app.css.gz',
        ].map(async (name) => [name, await readFile(resolve(directory, name))]),
    ),
);
const bootstrap = {
    name: 'Shower Monitor',
    version: '1.2.3',
    theme: 'light',
    location: '',
    location_max_bytes: 30,
    defaults: {
        mqtt_host: 'homeassistant.local',
        mqtt_port: 1883,
        ha_device_name: 'Shower Monitor',
    },
};
createServer((request, response) => {
    const url = new URL(request.url, 'http://127.0.0.1:4173');
    const config = {
        ...bootstrap,
        theme: url.searchParams.get('theme') === 'dark' ? 'dark' : 'light',
        location: url.searchParams.get('location') ?? '',
        defaults: {
            ...bootstrap.defaults,
            ha_device_name:
                'Shower Monitor' +
                (url.searchParams.get('location') ? ` - ${url.searchParams.get('location')}` : ''),
        },
    };
    response.setHeader('Cache-Control', 'no-store');
    if (url.pathname === '/') {
        response.setHeader('Content-Type', 'text/html; charset=utf-8');
        response.end(
            Buffer.concat([
                files['portal_prefix.html'],
                Buffer.from(config.theme),
                files['portal_middle.html'],
                Buffer.from(JSON.stringify(config)),
                files['portal_suffix.html'],
            ]),
        );
    } else if (url.pathname === '/app.js' || url.pathname === '/app.css') {
        response.setHeader(
            'Content-Type',
            url.pathname.endsWith('.js') ? 'application/javascript' : 'text/css',
        );
        response.setHeader('Content-Encoding', 'gzip');
        response.end(files[url.pathname.slice(1) + '.gz']);
    } else if (url.pathname === '/api/portal') {
        response.setHeader('Content-Type', 'application/json');
        response.end(JSON.stringify(config));
    } else {
        response.statusCode = 404;
        response.end('Not found');
    }
}).listen(4173, '127.0.0.1');
