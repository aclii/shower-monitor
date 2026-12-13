<script lang="ts">
    import Panel from './Panel.svelte';
    import Icon from './Icon.svelte';
    import { formatDuration, formatLitres, meterState, networkState } from '../status';
    import type {
        BatteryStatus,
        LastSession,
        LightReading,
        MeterStatus,
        NetworkStatus,
        Resource,
    } from '../types';

    let {
        network,
        meter,
        battery,
        light,
        lastSession,
    }: {
        network: Resource<NetworkStatus>;
        meter: Resource<MeterStatus>;
        battery: Resource<BatteryStatus>;
        light: Resource<LightReading>;
        lastSession: Resource<LastSession>;
    } = $props();
    const wifi = $derived(networkState(network.error ? null : network.data));
    const mqtt = $derived(meterState(meter.error ? null : meter.data));
</script>

<div class="summary-grid">
    <article class="summary-card" aria-label="Home Wi-Fi summary">
        <span class="summary-icon"><Icon name="wifi" /></span><span class="eyebrow">
            HOME WI-FI
        </span>
        <strong>{network.loading ? 'Checking…' : wifi.text}</strong>
    </article>
    <article class="summary-card" aria-label="MQTT summary">
        <span class="summary-icon"><Icon name="link" /></span><span class="eyebrow">
            MQTT BROKER
        </span>
        <strong
            class:error-text={mqtt.summary.tone === 'error'}
            class:warning-text={mqtt.summary.tone === 'warning'}
        >
            {meter.loading ? 'Checking…' : mqtt.summary.text}
        </strong>
    </article>
    <article class="summary-card" aria-label="Battery summary">
        <span class="summary-icon"><Icon name="battery" /></span><span class="eyebrow">
            BATTERY
        </span>
        <strong>
            {battery.loading
                ? 'Checking…'
                : battery.error || !battery.data
                  ? 'Unavailable'
                  : `${battery.data.percent}%`}
        </strong>
    </article>
    <article class="summary-card" aria-label="Room light summary">
        <span class="summary-icon"><Icon name="sun" /></span><span class="eyebrow">ROOM LIGHT</span>
        <strong>
            {light.loading
                ? 'Checking…'
                : light.error || !light.data
                  ? 'Unavailable'
                  : light.data.light_on === null
                    ? 'Not calibrated'
                    : light.data.light_on
                      ? 'On'
                      : 'Off'}
        </strong>
    </article>
</div>

<section class="last-session-panel" aria-label="Last water session">
    <Panel title="Last water session" description="Most recently completed session" icon="timer">
        {#if lastSession.loading}
            <p class="subtle">Loading last session…</p>
        {:else if lastSession.error}
            <p class="notice error" role="status">{lastSession.error}</p>
        {:else if lastSession.data?.have_session}
            <dl class="session-details">
                <div>
                    <dt>Date and time</dt>
                    <dd>{lastSession.data.completed_at ?? 'Unavailable'}</dd>
                </div>
                <div>
                    <dt>Duration</dt>
                    <dd>
                        {lastSession.data.duration_seconds === null
                            ? 'Unavailable'
                            : formatDuration(lastSession.data.duration_seconds)}
                    </dd>
                </div>
                <div>
                    <dt>Consumption</dt>
                    <dd>
                        {lastSession.data.litres === null
                            ? 'Unavailable'
                            : `${formatLitres(lastSession.data.litres)} L`}
                    </dd>
                </div>
            </dl>
        {:else}
            <p class="subtle">No water sessions recorded yet.</p>
        {/if}
    </Panel>
</section>
