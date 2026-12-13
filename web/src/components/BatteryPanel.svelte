<script lang="ts">
    import { onDestroy } from 'svelte';
    import Panel from './Panel.svelte';
    import Field from './Field.svelte';
    import { errorMessage, requestJson } from '../api';
    import type { BatteryCalibration, BatteryStatus, Resource, Tone } from '../types';

    let {
        battery,
        onSaved,
    }: {
        battery: Resource<BatteryStatus>;
        onSaved: () => void;
    } = $props();
    let meterMv = $state<number | undefined>();
    let busy = $state<'calibrating' | 'resetting' | null>(null);
    let message = $state('');
    let tone = $state<Tone>('ok');
    let result = $state<BatteryCalibration | null>(null);
    let form: HTMLFormElement;
    const lifetime = new AbortController();

    async function calibrate(event: SubmitEvent) {
        event.preventDefault();
        if (busy || !form.reportValidity()) return;
        busy = 'calibrating';
        message = '';
        result = null;
        try {
            result = await requestJson<BatteryCalibration>('/api/battery/calibrate', {
                fields: { meter_mv: String(meterMv) },
                signal: lifetime.signal,
            });
            message = 'Correction saved';
            tone = 'ok';
            onSaved();
        } catch (error) {
            if (!lifetime.signal.aborted) {
                message = errorMessage(error);
                tone = 'error';
            }
        } finally {
            busy = null;
        }
    }

    async function reset() {
        if (busy) return;
        busy = 'resetting';
        message = '';
        result = null;
        try {
            await requestJson<{ gain_ppm: number }>('/api/battery/reset', {
                fields: {},
                signal: lifetime.signal,
            });
            message = 'Default calibration restored.';
            tone = 'ok';
            onSaved();
        } catch (error) {
            if (!lifetime.signal.aborted) {
                message = errorMessage(error);
                tone = 'error';
            }
        } finally {
            busy = null;
        }
    }

    onDestroy(() => lifetime.abort());
</script>

<Panel title="Battery" description="Voltage and state of charge" icon="battery">
    {#if battery.data && !battery.error}
        <div class="battery-level">
            <strong>{battery.data.percent}<span>%</span></strong><span class="subtle">
                Battery charge
            </span>
        </div>
        <div
            class="level-track"
            role="progressbar"
            aria-label="Battery charge"
            aria-valuenow={battery.data.percent}
            aria-valuemin={0}
            aria-valuemax={100}
        >
            <span style:width="{Math.min(100, Math.max(0, battery.data.percent))}%"></span>
        </div>
        <dl class="status-list compact">
            <div>
                <dt>Voltage</dt>
                <dd>{(battery.data.corrected_mv / 1000).toFixed(3)} V</dd>
            </div>
            <div>
                <dt>Correction</dt>
                <dd>{(battery.data.gain_ppm / 10000).toFixed(2)}%</dd>
            </div>
        </dl>
    {:else}<p class="subtle">
            {battery.loading ? 'Reading battery…' : battery.error || 'Unavailable'}
        </p>{/if}
    <div class="form-divider"></div>
    <form bind:this={form} onsubmit={calibrate} aria-label="Battery calibration">
        <p class="calibration-help">
            Measure the battery connector with a multimeter. Keep USB/charging state unchanged
            between readings.
        </p>
        <fieldset disabled={busy !== null}>
            <Field id="battery-meter" label="Multimeter reading (mV)" hint="2500–5000 mV">
                <input
                    id="battery-meter"
                    name="meter_mv"
                    type="number"
                    min={2500}
                    max={5000}
                    step={1}
                    required
                    bind:value={meterMv}
                    aria-describedby="battery-meter-hint"
                />
            </Field>
            <div class="form-actions">
                <button class="button primary" type="submit">
                    {busy === 'calibrating' ? 'Sampling…' : 'Calibrate battery'}
                </button>
                <button class="button secondary" type="button" onclick={reset}>
                    {busy === 'resetting' ? 'Resetting…' : 'Reset calibration'}
                </button>
            </div>
        </fieldset>
        {#if message}
            <div class="notice {tone}" role="status">
                <p>{message}</p>
                {#if result}
                    <ul class="calibration-result">
                        <li>Current ADC: {(result.measured_mv / 1000).toFixed(3)} V</li>
                        <li>Corrected ADC: {(result.corrected_mv / 1000).toFixed(3)} V</li>
                        <li>Correction: {(result.gain_ppm / 10000).toFixed(2)}%</li>
                    </ul>
                {/if}
            </div>
        {/if}
    </form>
</Panel>
