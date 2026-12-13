<script lang="ts">
    import { onMount } from 'svelte';
    import Icon from './components/Icon.svelte';
    import Badge from './components/Badge.svelte';
    import Overview from './components/Overview.svelte';
    import Connectivity from './components/Connectivity.svelte';
    import Sensors from './components/Sensors.svelte';
    import WaterSession from './components/WaterSession.svelte';
    import Device from './components/Device.svelte';
    import { errorMessage, requestJson } from './api';
    import { startPolling } from './polling';
    import { networkState } from './status';
    import type {
        BatteryStatus,
        DeviceConfig,
        LastSession,
        LightReading,
        MeterStatus,
        NetworkStatus,
        Resource,
        StatusText,
    } from './types';

    type View = 'overview' | 'connectivity' | 'sensors' | 'water-session' | 'device';
    const pages: Record<View, { title: string; description: string }> = {
        overview: { title: 'Overview', description: '' },
        connectivity: {
            title: 'Connectivity',
            description: 'Connect to your home Wi-Fi and Home Assistant.',
        },
        sensors: {
            title: 'Sensors',
            description: 'Battery and room-light readings and calibration.',
        },
        'water-session': {
            title: 'Water session',
            description: 'Timing, periodic checks, and water-use sounds.',
        },
        device: {
            title: 'Device',
            description: 'Location, time zone, appearance, and firmware updates.',
        },
    };
    function viewFromHash(): View {
        if (location.hash === '#connectivity') return 'connectivity';
        if (location.hash === '#sensors') return 'sensors';
        if (location.hash === '#water-session') return 'water-session';
        if (location.hash === '#device') return 'device';
        return 'overview';
    }
    const empty = <T,>(): Resource<T> => ({ data: null, error: null, loading: true });
    let device = $state<DeviceConfig | null>(null);
    const deviceLabel = $derived(
        device ? `${device.name}${device.location ? ` [${device.location}]` : ''}` : '',
    );
    let startupError = $state('');
    let view = $state<View>(viewFromHash());
    let sensorsOpened = $state(false);
    let sessionOpened = $state(false);
    let deviceOpened = $state(false);
    let firmwareUpdating = $state(false);
    const page = $derived(pages[view]);
    let menuOpen = $state(false);
    let network = $state<Resource<NetworkStatus>>(empty());
    let meter = $state<Resource<MeterStatus>>(empty());
    let battery = $state<Resource<BatteryStatus>>(empty());
    let light = $state<Resource<LightReading>>(empty());
    let lastSession = $state<Resource<LastSession>>(empty());
    let refreshing = $state(false);
    let polling: ReturnType<typeof startPolling> | undefined;
    $effect(() => {
        // Keep form drafts and in-flight saves when navigating away.
        if (view === 'sensors') sensorsOpened = true;
        if (view === 'water-session') sessionOpened = true;
        if (view === 'device') deviceOpened = true;
    });
    $effect(() => {
        if (device) document.title = `${deviceLabel} v${device.version}`;
    });
    const networkBadge = $derived.by((): StatusText => {
        if (network.loading) return { text: 'Checking Wi-Fi…', tone: 'muted' };
        if (network.error || !network.data)
            return { text: 'Wi-Fi status unavailable', tone: 'muted' };
        if (network.data.setup_ap_active)
            return { text: 'Setup access point active', tone: 'warning' };
        const status = networkState(network.data);
        return { text: `Home Wi-Fi ${status.text.toLowerCase()}`, tone: status.tone };
    });

    async function update<T>(
        path: string,
        signal: AbortSignal,
        apply: (value: Resource<T>) => void,
    ) {
        try {
            const data = await requestJson<T>(path, { signal });
            if (!signal.aborted) apply({ data, error: null, loading: false });
        } catch (error) {
            if (!signal.aborted) apply({ data: null, error: errorMessage(error), loading: false });
        }
    }

    async function refresh(signal: AbortSignal) {
        refreshing = true;
        const requests = [
            update<NetworkStatus>('/api/network', signal, (value) => (network = value)),
            update<MeterStatus>('/api/meter/status', signal, (value) => (meter = value)),
        ];
        if (view === 'overview' || view === 'sensors') {
            requests.push(
                update<BatteryStatus>('/api/battery', signal, (value) => (battery = value)),
            );
            requests.push(update<LightReading>('/api/light', signal, (value) => (light = value)));
        }
        await Promise.all(requests);
        if (view === 'overview' && !signal.aborted) {
            // Follow the live-status batch to keep concurrent requests bounded.
            await update<LastSession>(
                '/api/session/last',
                signal,
                (value) => (lastSession = value),
            );
        }
        if (!signal.aborted) refreshing = false;
    }

    function setFirmwareUpdating(updating: boolean) {
        firmwareUpdating = updating;
        if (updating) {
            polling?.stop();
            refreshing = false;
        } else {
            polling = startPolling(refresh);
        }
    }

    function selectView(next: View) {
        view = next;
        location.hash = next;
        menuOpen = false;
        if (!firmwareUpdating) polling?.refresh();
    }

    function syncHash() {
        const next = viewFromHash();
        if (view !== next) {
            view = next;
            if (!firmwareUpdating) polling?.refresh();
        }
        menuOpen = false;
    }

    onMount(() => {
        const controller = new AbortController();
        async function start() {
            try {
                const inline = document.getElementById('device-config')?.textContent?.trim();
                device =
                    inline && inline !== '__DEVICE_CONFIG__'
                        ? (JSON.parse(inline) as DeviceConfig)
                        : await requestJson<DeviceConfig>('/api/portal', {
                              signal: controller.signal,
                          });
                document.documentElement.dataset.theme = device.theme;
                polling = startPolling(refresh);
            } catch (error) {
                if (!controller.signal.aborted) startupError = errorMessage(error);
            }
        }
        void start();
        return () => {
            controller.abort();
            polling?.stop();
        };
    });
</script>

<svelte:window
    onhashchange={syncHash}
    onkeydown={(event) => {
        if (event.key === 'Escape') menuOpen = false;
    }}
/>

{#if !device}
    <main class="startup">
        <span class="brand-symbol"><Icon name="drop" size={28} /></span>
        <h1>{startupError ? 'Device unavailable' : 'Connecting to your device…'}</h1>
        {#if startupError}<p>{startupError}</p>
            <button class="button primary" onclick={() => location.reload()}>Try again</button>{/if}
    </main>
{:else}
    <div class="app-shell">
        {#if menuOpen}<button
                class="nav-overlay"
                aria-label="Close navigation"
                onclick={() => (menuOpen = false)}
            ></button>{/if}
        <aside class:open={menuOpen} id="navigation" class="sidebar">
            <a class="brand" href="#overview" onclick={() => selectView('overview')}>
                <span class="brand-symbol"><Icon name="drop" size={25} /></span><span>
                    {device.name}<small>Water-use reminder</small>
                </span>
            </a>
            <nav aria-label="Main navigation">
                <p class="nav-label">MONITOR</p>
                <a
                    href="#overview"
                    class:active={view === 'overview'}
                    aria-current={view === 'overview' ? 'page' : undefined}
                    onclick={() => selectView('overview')}
                >
                    <Icon name="overview" />Overview
                </a>
                <p class="nav-label">CONFIGURATION</p>
                <a
                    href="#device"
                    class:active={view === 'device'}
                    aria-current={view === 'device' ? 'page' : undefined}
                    onclick={() => selectView('device')}
                >
                    <Icon name="settings" />Device
                </a>
                <a
                    href="#connectivity"
                    class:active={view === 'connectivity'}
                    aria-current={view === 'connectivity' ? 'page' : undefined}
                    onclick={() => selectView('connectivity')}
                >
                    <Icon name="wifi" />Connectivity
                </a>
                <a
                    href="#sensors"
                    class:active={view === 'sensors'}
                    aria-current={view === 'sensors' ? 'page' : undefined}
                    onclick={() => selectView('sensors')}
                >
                    <Icon name="sun" />Sensors
                </a>
                <a
                    href="#water-session"
                    class:active={view === 'water-session'}
                    aria-current={view === 'water-session' ? 'page' : undefined}
                    onclick={() => selectView('water-session')}
                >
                    <Icon name="timer" />Water session
                </a>
            </nav>
            <div class="sidebar-footer">
                <span class="device-label">FIRMWARE</span><strong>v{device.version}</strong>
            </div>
        </aside>

        <div class="workspace">
            <header class="topbar">
                <button
                    class="icon-button mobile-menu"
                    aria-label={menuOpen ? 'Close navigation' : 'Open navigation'}
                    aria-expanded={menuOpen}
                    aria-controls="navigation"
                    onclick={() => (menuOpen = !menuOpen)}
                >
                    <Icon name={menuOpen ? 'close' : 'menu'} />
                </button>
                <span class="breadcrumb">
                    <span class="device-name" title={deviceLabel}>
                        {device.name}{#if device.location}<span class="device-location">
                                {` [${device.location}]`}
                            </span>{/if}
                    </span><span class="breadcrumb-separator">/</span><strong>
                        {page.title}
                    </strong>
                </span>
                <div class="topbar-status" role="status" aria-label="Network status">
                    <Badge {...networkBadge} />
                </div>
            </header>

            <main id="main-content" class="main-content" class:overview-page={view === 'overview'}>
                <div class="page-heading">
                    <div>
                        {#if view !== 'overview'}<p class="eyebrow">DEVICE SETTINGS</p>{/if}
                        <h1>{page.title}</h1>
                        {#if page.description}<p>{page.description}</p>{/if}
                    </div>
                    <button
                        class="button secondary refresh-button"
                        aria-label="Refresh"
                        onclick={() => polling?.refresh()}
                        disabled={refreshing || firmwareUpdating}
                    >
                        <Icon name="refresh" size={17} /><span>Refresh</span>
                    </button>
                </div>
                {#if firmwareUpdating && view !== 'device'}
                    <p class="notice warning" role="status">
                        Firmware update in progress. <a
                            href="#device"
                            onclick={() => selectView('device')}
                        >
                            View update
                        </a>
                    </p>
                {/if}
                {#if view === 'overview'}<Overview
                        {network}
                        {meter}
                        {battery}
                        {light}
                        {lastSession}
                    />{/if}
                {#if sensorsOpened}
                    <fieldset hidden={view !== 'sensors'} disabled={firmwareUpdating}>
                        <Sensors {battery} {light} onSaved={() => polling?.refresh()} />
                    </fieldset>
                {/if}
                {#if sessionOpened}
                    <fieldset hidden={view !== 'water-session'} disabled={firmwareUpdating}>
                        <WaterSession />
                    </fieldset>
                {/if}
                {#if deviceOpened}
                    <div hidden={view !== 'device'}>
                        <Device
                            {device}
                            updating={firmwareUpdating}
                            onThemeSaved={(theme) => {
                                if (device) device = { ...device, theme };
                                document.documentElement.dataset.theme = theme;
                            }}
                            onTimeSaved={() => polling?.refresh()}
                            onUpdating={setFirmwareUpdating}
                            onLocationSaved={(config) => {
                                if (device)
                                    device = {
                                        ...device,
                                        location: config.location,
                                        defaults: {
                                            ...device.defaults,
                                            ha_device_name: config.defaults.ha_device_name,
                                        },
                                    };
                            }}
                        />
                    </div>
                {/if}
                <fieldset hidden={view !== 'connectivity'} disabled={firmwareUpdating}>
                    <Connectivity {device} {network} {meter} onSaved={() => polling?.refresh()} />
                </fieldset>
                {#if view !== 'overview'}<footer class="page-footer">
                        {device.name} <span>v{device.version}</span><span>
                            {firmwareUpdating
                                ? 'Status updates paused during firmware installation'
                                : 'Status updates every 5 seconds while this page is visible'}
                        </span>
                    </footer>{/if}
            </main>
        </div>
    </div>
{/if}
