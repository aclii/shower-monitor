import { afterEach, beforeEach, expect, it, vi } from 'vitest';
import { startPolling } from './polling';

let hidden = false;
let visibility: EventTarget;

beforeEach(() => {
    vi.useFakeTimers();
    hidden = false;
    visibility = new EventTarget();
    vi.stubGlobal('document', {
        get hidden() {
            return hidden;
        },
        addEventListener: visibility.addEventListener.bind(visibility),
        removeEventListener: visibility.removeEventListener.bind(visibility),
    });
});
afterEach(() => {
    vi.useRealTimers();
    vi.unstubAllGlobals();
});

it('pauses while hidden, resumes immediately, and cleans up', async () => {
    const work = vi.fn(async (_signal: AbortSignal) => {});
    const polling = startPolling(work);
    await vi.advanceTimersByTimeAsync(5000);
    expect(work).toHaveBeenCalledTimes(2);
    hidden = true;
    visibility.dispatchEvent(new Event('visibilitychange'));
    await vi.advanceTimersByTimeAsync(60000);
    expect(work).toHaveBeenCalledTimes(2);
    hidden = false;
    visibility.dispatchEvent(new Event('visibilitychange'));
    expect(work).toHaveBeenCalledTimes(3);
    polling.stop();
    await vi.advanceTimersByTimeAsync(60000);
    expect(work).toHaveBeenCalledTimes(3);
});

it('does not overlap slow polls and cancels an old request on refresh', async () => {
    const signals: AbortSignal[] = [];
    let complete: (() => void) | undefined;
    const polling = startPolling((signal) => {
        signals.push(signal);
        return new Promise<void>((resolve) => {
            complete = resolve;
        });
    });
    await vi.advanceTimersByTimeAsync(30000);
    expect(signals).toHaveLength(1);
    polling.refresh();
    expect(signals[0].aborted).toBe(true);
    expect(signals).toHaveLength(2);
    complete?.();
    await vi.advanceTimersByTimeAsync(4999);
    expect(signals).toHaveLength(2);
    await vi.advanceTimersByTimeAsync(1);
    expect(signals).toHaveLength(3);
    polling.stop();
    expect(signals[2].aborted).toBe(true);
});
