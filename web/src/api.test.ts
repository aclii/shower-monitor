import { afterEach, expect, it, vi } from 'vitest';
import { requestJson } from './api';

afterEach(() => {
    vi.unstubAllGlobals();
    vi.useRealTimers();
});

it('sends special characters and passwords in the POST body', async () => {
    const fetch = vi.fn(async () => Response.json({ message: 'Saved' }));
    vi.stubGlobal('fetch', fetch);
    const fields = { ssid: 'Bathroom & home', password: 'private+=&value' };
    await requestJson('/api/wifi', { fields });
    const [url, options] = fetch.mock.calls[0] as unknown as [string, RequestInit];
    expect(url).toBe('/api/wifi');
    expect(options.method).toBe('POST');
    expect(Object.fromEntries(options.body as URLSearchParams)).toEqual(fields);
    expect(options.cache).toBe('no-store');
});

it('shows the firmware explanation for rejected settings', async () => {
    vi.stubGlobal(
        'fetch',
        vi.fn(async () =>
            Response.json(
                {
                    error: 'wifi_save_failed',
                    message: 'Could not save Home Wi-Fi settings. Try again.',
                },
                { status: 500 },
            ),
        ),
    );
    await expect(requestJson('/api/wifi', { fields: {} })).rejects.toThrow(
        'Could not save Home Wi-Fi settings. Try again.',
    );
});

it('handles a non-JSON response without exposing parsing errors', async () => {
    vi.stubGlobal(
        'fetch',
        vi.fn(async () => new Response('<html>Setup</html>')),
    );
    await expect(requestJson('/api/network')).rejects.toThrow('unexpected response');
});

it('explains a dropped Wi-Fi connection', async () => {
    vi.stubGlobal(
        'fetch',
        vi.fn(async () => {
            throw new TypeError('Failed to fetch');
        }),
    );
    await expect(requestJson('/api/network')).rejects.toThrow('Check your Wi-Fi connection');
});

function abortableFetch() {
    vi.stubGlobal(
        'fetch',
        vi.fn(
            (_path: string, options: RequestInit) =>
                new Promise((_resolve, reject) =>
                    options.signal?.addEventListener(
                        'abort',
                        () => reject(new DOMException('Aborted', 'AbortError')),
                        { once: true },
                    ),
                ),
        ),
    );
}

it('times out an unresponsive device', async () => {
    vi.useFakeTimers();
    abortableFetch();
    const request = expect(requestJson('/api/network')).rejects.toThrow('device did not respond');
    await vi.advanceTimersByTimeAsync(10_000);
    await request;
});

it('keeps page lifecycle cancellation distinct from a connection failure', async () => {
    abortableFetch();
    const controller = new AbortController();
    const request = expect(
        requestJson('/api/network', { signal: controller.signal }),
    ).rejects.toMatchObject({ name: 'AbortError' });
    controller.abort();
    await request;
});
