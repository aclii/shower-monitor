<script lang="ts">
    import { onMount } from 'svelte';
    import Panel from './Panel.svelte';
    import Field from './Field.svelte';
    import { errorMessage, requestJson } from '../api';
    import type { LightConfig, LightReading, Resource, Tone } from '../types';

    let {
        light,
        onSaved,
    }: {
        light: Resource<LightReading>;
        onSaved: () => void;
    } = $props();
    let draft = $state({
        off_raw: undefined as number | undefined,
        on_raw: undefined as number | undefined,
        hysteresis_percent: undefined as number | undefined,
        wake_interval_seconds: undefined as number | undefined,
    });
    let configLoading = $state(true);
    let configLoaded = $state(false);
    let saving = $state(false);
    let message = $state('');
    let tone = $state<Tone>('ok');
    let form: HTMLFormElement;
    const lifetime = new AbortController();
    const canCapture = $derived(!light.loading && !light.error && light.data !== null);

    async function loadConfig() {
        configLoading = true;
        message = '';
        try {
            const config = await requestJson<LightConfig>('/api/light/config', {
                signal: lifetime.signal,
            });
            draft = {
                off_raw: config.configured ? config.light_off_threshold_raw : undefined,
                on_raw: config.configured ? config.light_on_threshold_raw : undefined,
                hysteresis_percent: config.hysteresis_percent,
                wake_interval_seconds: config.wake_interval_seconds,
            };
            configLoaded = true;
            if (!config.configured) {
                message =
                    'Light thresholds are not configured. Capture a reading with the room light off and on.';
                tone = 'warning';
            }
        } catch (error) {
            if (!lifetime.signal.aborted) {
                message = errorMessage(error);
                tone = 'error';
            }
            configLoaded = false;
        } finally {
            configLoading = false;
        }
    }

    function clearThresholdValidity() {
        (form.elements.namedItem('on_raw') as HTMLInputElement).setCustomValidity('');
    }

    function capture(endpoint: 'off_raw' | 'on_raw') {
        if (!configLoaded || saving || !canCapture || !light.data) return;
        draft[endpoint] = light.data.average_raw;
        clearThresholdValidity();
        message = `Current reading copied to the light-${endpoint === 'off_raw' ? 'off' : 'on'} threshold.`;
        tone = 'ok';
    }

    async function save(event: SubmitEvent) {
        event.preventDefault();
        if (!configLoaded || saving) return;
        (form.elements.namedItem('on_raw') as HTMLInputElement).setCustomValidity(
            draft.off_raw === draft.on_raw ? 'Light-off and light-on thresholds must differ.' : '',
        );
        if (!form.reportValidity()) return;
        saving = true;
        message = '';
        try {
            await requestJson<{ message: string }>('/api/light/config', {
                fields: {
                    off_raw: String(draft.off_raw),
                    on_raw: String(draft.on_raw),
                    hysteresis_percent: String(draft.hysteresis_percent),
                    wake_interval_seconds: String(draft.wake_interval_seconds),
                },
                signal: lifetime.signal,
            });
            message = 'Light settings saved. Changes apply the next time standby starts.';
            tone = 'ok';
            onSaved();
        } catch (error) {
            if (!lifetime.signal.aborted) {
                message = errorMessage(error);
                tone = 'error';
            }
        } finally {
            saving = false;
        }
    }

    onMount(() => {
        void loadConfig();
        return () => lifetime.abort();
    });
</script>

<Panel title="Room light" description="Light sensor reading and calibration" icon="sun">
    <dl class="status-list">
        <div>
            <dt>Current</dt>
            <dd>{light.data && !light.error ? light.data.average_raw : 'Unavailable'}</dd>
        </div>
        <div>
            <dt>Minimum</dt>
            <dd>{light.data && !light.error ? light.data.minimum_raw : 'Unavailable'}</dd>
        </div>
        <div>
            <dt>Maximum</dt>
            <dd>{light.data && !light.error ? light.data.maximum_raw : 'Unavailable'}</dd>
        </div>
    </dl>
    {#if light.error}<p class="notice error" role="status">{light.error}</p>{/if}
    <div class="form-divider"></div>
    <form bind:this={form} onsubmit={save} aria-label="Room light calibration">
        <p class="calibration-help">
            Capture a reading with the room light off, then on, with the device in its installed
            position. Either threshold can be higher.
        </p>
        <fieldset disabled={!configLoaded || configLoading || saving}>
            <div class="form-grid">
                <Field id="light-off" label="Light-off threshold" hint="0–4095">
                    <input
                        id="light-off"
                        name="off_raw"
                        type="number"
                        min={0}
                        max={4095}
                        step={1}
                        required
                        bind:value={draft.off_raw}
                        aria-describedby="light-off-hint"
                        oninput={clearThresholdValidity}
                    />
                    <button
                        class="button capture"
                        type="button"
                        aria-label="Use current reading for light off"
                        disabled={!canCapture}
                        onclick={() => capture('off_raw')}
                    >
                        Use current reading
                    </button>
                </Field>
                <Field id="light-on" label="Light-on threshold" hint="0–4095">
                    <input
                        id="light-on"
                        name="on_raw"
                        type="number"
                        min={0}
                        max={4095}
                        step={1}
                        required
                        bind:value={draft.on_raw}
                        aria-describedby="light-on-hint"
                        oninput={clearThresholdValidity}
                    />
                    <button
                        class="button capture"
                        type="button"
                        aria-label="Use current reading for light on"
                        disabled={!canCapture}
                        onclick={() => capture('on_raw')}
                    >
                        Use current reading
                    </button>
                </Field>
                <Field
                    id="light-hysteresis"
                    label="Threshold hysteresis (%)"
                    hint="5–50% of the calibrated range on either side of its midpoint."
                >
                    <input
                        id="light-hysteresis"
                        name="hysteresis_percent"
                        type="number"
                        min={5}
                        max={50}
                        step={1}
                        required
                        bind:value={draft.hysteresis_percent}
                        aria-describedby="light-hysteresis-hint"
                    />
                </Field>
                <Field
                    id="light-interval"
                    label="Light sampling and wake interval (seconds)"
                    hint="10–3600 seconds between light checks in standby."
                >
                    <input
                        id="light-interval"
                        name="wake_interval_seconds"
                        type="number"
                        min={10}
                        max={3600}
                        step={1}
                        required
                        bind:value={draft.wake_interval_seconds}
                        aria-describedby="light-interval-hint"
                    />
                </Field>
            </div>
            <div class="form-actions">
                <button class="button primary" type="submit">
                    {configLoading
                        ? 'Loading settings…'
                        : saving
                          ? 'Saving…'
                          : 'Save light settings'}
                </button>
            </div>
        </fieldset>
        {#if message}<p class="notice {tone}" role="status">{message}</p>{/if}
        {#if !configLoaded && !configLoading}
            <button class="button secondary" type="button" onclick={loadConfig}>
                Reload light settings
            </button>
        {/if}
    </form>
</Panel>
