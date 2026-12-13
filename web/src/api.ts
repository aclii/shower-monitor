interface RequestOptions {
    signal?: AbortSignal;
    fields?: Record<string, string>;
}

/** JSON API client. Credentials are sent only in form-encoded POST bodies. */
export async function requestJson<T>(path: string, options: RequestOptions = {}): Promise<T> {
    const controller = new AbortController();
    const abort = () => controller.abort();
    options.signal?.addEventListener('abort', abort, { once: true });
    if (options.signal?.aborted) controller.abort();
    const timeout = setTimeout(abort, 10_000);
    try {
        const response = await fetch(path, {
            method: options.fields ? 'POST' : 'GET',
            headers: options.fields
                ? { 'Content-Type': 'application/x-www-form-urlencoded' }
                : undefined,
            body: options.fields ? new URLSearchParams(options.fields) : undefined,
            cache: 'no-store',
            signal: controller.signal,
        });
        const data = await response.json().catch(() => null);
        if (!response.ok) {
            throw new Error(
                data?.message || `The device could not complete this request (${response.status}).`,
            );
        }
        if (data === null)
            throw new Error('The device returned an unexpected response. Try again.');
        return data as T;
    } catch (error) {
        if (options.signal?.aborted) throw error;
        if (controller.signal.aborted)
            throw new Error('The device did not respond. Check its connection and try again.');
        if (error instanceof TypeError)
            throw new Error('Could not reach the device. Check your Wi-Fi connection.');
        throw error;
    } finally {
        clearTimeout(timeout);
        options.signal?.removeEventListener('abort', abort);
    }
}

export function errorMessage(error: unknown): string {
    return error instanceof Error ? error.message : 'Could not complete the request. Try again.';
}
