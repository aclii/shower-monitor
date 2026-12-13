<script lang="ts">
    import { onMount } from 'svelte';
    import Panel from './Panel.svelte';
    import Field from './Field.svelte';
    import { errorMessage, requestJson } from '../api';
    import type { SessionTiming, SessionTimingConfig, Tone } from '../types';

    const fields: {
        key: keyof SessionTiming;
        label: string;
        min: number;
        max: number;
        hint: string;
    }[] = [
        {
            key: 'meter_check_interval_seconds',
            label: 'Meter update interval (seconds)',
            min: 1,
            max: 60,
            hint: '1–60 seconds between meter and session-screen updates.',
        },
        {
            key: 'sound_check_interval_seconds',
            label: 'Sound check interval (seconds)',
            min: 2,
            max: 60,
            hint: '2–60 seconds between checks for running water.',
        },
        {
            key: 'quiet_checks_to_end',
            label: 'Quiet/no-water checks to end session',
            min: 1,
            max: 10,
            hint: '1–10 consecutive checks without running water end the session.',
        },
        {
            key: 'meter_idle_timeout_seconds',
            label: 'No meter increase timeout (seconds)',
            min: 10,
            max: 3600,
            hint: '10–3600 seconds. Allow longer than the meter’s normal update interval.',
        },
    ];
    let draft = $state<{ [Key in keyof SessionTiming]: number | undefined }>({
        meter_check_interval_seconds: undefined,
        sound_check_interval_seconds: undefined,
        quiet_checks_to_end: undefined,
        meter_idle_timeout_seconds: undefined,
    });
    let defaults = $state<SessionTiming | null>(null);
    let configLoading = $state(true);
    let configLoaded = $state(false);
    let saving = $state(false);
    let message = $state('');
    let tone = $state<Tone>('ok');
    let form: HTMLFormElement;
    const lifetime = new AbortController();

    async function loadConfig() {
        configLoading = true;
        message = '';
        try {
            const config = await requestJson<SessionTimingConfig>('/api/session/timing', {
                signal: lifetime.signal,
            });
            defaults = config.defaults;
            for (const { key } of fields) draft[key] = config[key];
            configLoaded = true;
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

    async function save(event: SubmitEvent) {
        event.preventDefault();
        const savedDefaults = defaults;
        if (!configLoaded || !savedDefaults || saving || !form.reportValidity()) return;
        saving = true;
        message = '';
        try {
            await requestJson<{ message: string }>('/api/session/timing', {
                fields: Object.fromEntries(
                    fields.map(({ key }) => [key, draft[key] == null ? '' : String(draft[key])]),
                ),
                signal: lifetime.signal,
            });
            for (const { key } of fields) draft[key] ??= savedDefaults[key];
            message = 'Session timing saved. Changes apply to the next water session.';
            tone = 'ok';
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

<Panel
    title="Timing and checks"
    description="Periodic updates and automatic session completion"
    icon="timer"
>
    <form bind:this={form} onsubmit={save} aria-label="Water session timing">
        <p class="form-intro">
            A session ends after enough quiet/no-water checks or when the meter stops increasing.
            Leave a field blank to use the shown default.
        </p>
        <fieldset disabled={!configLoaded || configLoading || saving}>
            <div class="form-grid">
                {#each fields as field (field.key)}
                    <Field id="timing-{field.key}" label={field.label} hint={field.hint}>
                        <input
                            id="timing-{field.key}"
                            name={field.key}
                            type="number"
                            min={field.min}
                            max={field.max}
                            step={1}
                            bind:value={draft[field.key]}
                            placeholder={defaults ? String(defaults[field.key]) : ''}
                            aria-describedby="timing-{field.key}-hint"
                        />
                    </Field>
                {/each}
            </div>
            <div class="form-actions">
                <button class="button primary" type="submit">
                    {configLoading
                        ? 'Loading settings…'
                        : saving
                          ? 'Saving…'
                          : 'Save session timing'}
                </button>
            </div>
        </fieldset>
        {#if message}<p class="notice {tone}" role="status">{message}</p>{/if}
        {#if !configLoaded && !configLoading}
            <button class="button secondary" type="button" onclick={loadConfig}>
                Reload session timing
            </button>
        {/if}
    </form>
</Panel>
