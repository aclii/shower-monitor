import { afterEach, expect, it, vi } from 'vitest';
import { firmwareFileError, uploadFirmware } from './firmware';

afterEach(() => vi.unstubAllGlobals());

const file = () => new File([new Uint8Array([0xe9, 0, 255, 38])], 'firmware.bin');

class UploadRequest {
    static current: UploadRequest;
    constructor() {
        UploadRequest.current = this;
    }
    open = vi.fn();
    setRequestHeader = vi.fn();
    send = vi.fn();
    abort = vi.fn(() => this.onabort?.());
    timeout = 0;
    status = 200;
    responseText = '{"message":"Firmware installed. Restarting…"}';
    upload: {
        onprogress?: (event: { loaded: number; total: number; lengthComputable: boolean }) => void;
    } = {};
    onload?: () => void;
    onerror?: () => void;
    ontimeout?: () => void;
    onabort?: () => void;
}

function start() {
    vi.stubGlobal('XMLHttpRequest', UploadRequest);
    const controller = new AbortController();
    const progress = vi.fn();
    const image = file();
    const result = uploadFirmware(image, progress, controller.signal);
    return { controller, progress, image, result, xhr: UploadRequest.current };
}

it('rejects initial USB images and invalid selections before upload', () => {
    expect(firmwareFileError()).toContain('Choose an application .bin');
    expect(firmwareFileError(new File(['image'], 'firmware.zip'))).toContain('.bin');
    expect(firmwareFileError(new File(['image'], 'FIRMWARE-INITIAL (1).BIN'))).toContain(
        'USB installation',
    );
    expect(firmwareFileError(new File(['image'], 'firmware-initial-switched-i2c.bin'))).toContain(
        'USB installation',
    );
    expect(firmwareFileError(new File([], 'firmware.bin'))).toContain('empty');
    expect(firmwareFileError(file())).toBeNull();
    expect(firmwareFileError(new File(['image'], 'firmware-switched-i2c.bin'))).toBeNull();
});

it('sends the original file and waits for acknowledgement after all bytes are sent', async () => {
    const { image, xhr, result, progress } = start();
    const completed = vi.fn();
    void result.then(completed);
    expect(xhr.open).toHaveBeenCalledWith('POST', '/api/firmware');
    expect(xhr.setRequestHeader).toHaveBeenCalledWith('Content-Type', 'application/octet-stream');
    expect(xhr.send).toHaveBeenCalledExactlyOnceWith(image);
    expect(xhr.timeout).toBe(180_000);
    xhr.upload.onprogress?.({ loaded: 50, total: 100, lengthComputable: true });
    expect(progress).toHaveBeenLastCalledWith(50);
    xhr.upload.onprogress?.({ loaded: 100, total: 100, lengthComputable: true });
    await Promise.resolve();
    expect(progress).toHaveBeenLastCalledWith(100);
    expect(completed).not.toHaveBeenCalled();
    xhr.onload?.();
    await result;
    expect(completed).toHaveBeenCalledOnce();
});

it('uses the firmware explanation for rejected images', async () => {
    const { xhr, result } = start();
    const rejected = expect(result).rejects.toThrow('The image is too large.');
    xhr.status = 413;
    xhr.responseText = '{"message":"The image is too large."}';
    xhr.onload?.();
    await rejected;
    expect(xhr.send).toHaveBeenCalledOnce();
});

it('does not treat an HTML response or an empty acknowledgement as installation success', async () => {
    for (const response of ['<html>Unavailable</html>', '{}', 'null']) {
        const { xhr, result } = start();
        const rejected = expect(result).rejects.toThrow('did not confirm installation');
        xhr.responseText = response;
        xhr.onload?.();
        await rejected;
    }
});

it('explains timeouts without retrying an update', async () => {
    const { xhr, result } = start();
    const rejected = expect(result).rejects.toThrow('timed out');
    xhr.ontimeout?.();
    await rejected;
    expect(xhr.send).toHaveBeenCalledOnce();
});

it('cancels an upload when its page is destroyed and detaches the abort listener', async () => {
    const { xhr, result, controller } = start();
    const remove = vi.spyOn(controller.signal, 'removeEventListener');
    const rejected = expect(result).rejects.toMatchObject({ name: 'AbortError' });
    controller.abort();
    await rejected;
    expect(xhr.abort).toHaveBeenCalledOnce();
    expect(remove).toHaveBeenCalledWith('abort', expect.any(Function));
});

it('never sends an image after cancellation', async () => {
    vi.stubGlobal('XMLHttpRequest', UploadRequest);
    const controller = new AbortController();
    controller.abort();
    await expect(uploadFirmware(file(), vi.fn(), controller.signal)).rejects.toMatchObject({
        name: 'AbortError',
    });
    expect(UploadRequest.current.send).not.toHaveBeenCalled();
});
