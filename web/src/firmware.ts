/** Validate the selected application image before opening an upload connection. */
export function firmwareFileError(file?: File): string | null {
    if (!file) return 'Choose an application .bin file for your board.';
    if (!file.name.toLowerCase().endsWith('.bin')) return 'Choose a .bin firmware file.';
    if (file.name.toLowerCase().startsWith('firmware-initial'))
        return 'Use an application image for portal updates. Initial images are for USB installation.';
    if (file.size === 0)
        return 'The firmware file is empty. Choose an application image from a release.';
    return null;
}

/** Send the raw application image once, reporting bytes sent separately from installation.
 * The device validates the image before acknowledging success and restarting.
 */
export function uploadFirmware(
    file: File,
    onProgress: (percent: number) => void,
    signal: AbortSignal,
): Promise<void> {
    return new Promise((resolve, reject) => {
        const xhr = new XMLHttpRequest();
        const abort = () => xhr.abort();
        const finish = (error?: Error) => {
            signal.removeEventListener('abort', abort);
            if (error) reject(error);
            else resolve();
        };
        if (signal.aborted) {
            reject(new DOMException('Aborted', 'AbortError'));
            return;
        }
        xhr.open('POST', '/api/firmware');
        xhr.setRequestHeader('Content-Type', 'application/octet-stream');
        xhr.timeout = 180_000;
        xhr.upload.onprogress = (event) => {
            if (event.lengthComputable)
                onProgress(Math.min(100, Math.round((event.loaded * 100) / event.total)));
        };
        xhr.onload = () => {
            let data: { message?: string } | null = null;
            try {
                data = JSON.parse(xhr.responseText);
            } catch {
                // An HTML error or dropped response is not an installation acknowledgement.
            }
            if (xhr.status < 200 || xhr.status >= 300)
                finish(new Error(data?.message || `Firmware update failed (${xhr.status}).`));
            else if (!data?.message)
                finish(
                    new Error(
                        'The device did not confirm installation. Check its firmware version before trying again.',
                    ),
                );
            else finish();
        };
        xhr.onerror = () =>
            finish(
                new Error(
                    'Upload connection failed. Check the device and its firmware version before trying again.',
                ),
            );
        xhr.ontimeout = () =>
            finish(
                new Error(
                    'Firmware upload timed out. Check the device and its firmware version before trying again.',
                ),
            );
        xhr.onabort = () => finish(new DOMException('Aborted', 'AbortError'));
        signal.addEventListener('abort', abort, { once: true });
        try {
            xhr.send(file);
        } catch (error) {
            finish(
                error instanceof Error ? error : new Error('Could not start the firmware upload.'),
            );
        }
    });
}
