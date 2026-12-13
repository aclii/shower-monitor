/** Poll serially while visible. Refresh cancels old GETs, never form submissions. */
export function startPolling(task: (signal: AbortSignal) => Promise<void>, intervalMs = 5000) {
    let timer: ReturnType<typeof setTimeout> | undefined;
    let controller: AbortController | undefined;
    let stopped = false;
    let generation = 0;

    async function run() {
        if (stopped || document.hidden) return;
        const current = ++generation;
        controller = new AbortController();
        try {
            await task(controller.signal);
        } finally {
            if (!stopped && !document.hidden && current === generation) {
                timer = setTimeout(() => {
                    void run();
                }, intervalMs);
            }
        }
    }

    function refresh() {
        ++generation;
        clearTimeout(timer);
        controller?.abort();
        void run();
    }

    document.addEventListener('visibilitychange', refresh);
    refresh();
    return {
        refresh,
        stop() {
            stopped = true;
            ++generation;
            clearTimeout(timer);
            controller?.abort();
            document.removeEventListener('visibilitychange', refresh);
        },
    };
}
