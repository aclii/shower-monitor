<script lang="ts">
    import { onMount } from 'svelte';
    import Panel from './Panel.svelte';
    import Field from './Field.svelte';
    import { errorMessage, requestJson } from '../api';
    import type { TimezoneConfig, Tone } from '../types';

    let { disabled = false, onSaved }: { disabled?: boolean; onSaved: () => void } = $props();
    let config = $state<TimezoneConfig | null>(null);
    let zone = $state<number>();
    let loading = $state(true);
    let saving = $state(false);
    let message = $state('');
    let tone = $state<Tone>('ok');
    const lifetime = new AbortController();

    async function loadConfig() {
        loading = true;
        message = '';
        try {
            config = await requestJson<TimezoneConfig>('/api/timezone', {
                signal: lifetime.signal,
            });
            zone = config.zone;
        } catch (error) {
            if (!lifetime.signal.aborted) {
                message = errorMessage(error);
                tone = 'error';
            }
        } finally {
            loading = false;
        }
    }

    async function save(event: SubmitEvent) {
        event.preventDefault();
        if (disabled || !config || saving || zone == null) return;
        saving = true;
        message = '';
        try {
            await requestJson('/api/timezone', {
                fields: { zone: String(zone) },
                signal: lifetime.signal,
            });
            message = 'Time zone saved. Local times follow its daylight saving rules.';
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

<Panel
    title="Time zone"
    description="Local times on the display and in session history"
    icon="clock"
>
    <form onsubmit={save} aria-label="Time zone">
        <fieldset disabled={disabled || !config || loading || saving}>
            <Field
                id="timezone"
                label="Local time zone"
                hint="Daylight saving changes follow the selected region."
            >
                <select id="timezone" bind:value={zone} required aria-describedby="timezone-hint">
                    {#each config?.zones ?? [] as option (option.id)}
                        <option value={option.id}>{option.name}</option>
                    {/each}
                </select>
            </Field>
            <div class="form-actions">
                <button class="button primary" type="submit">
                    {loading ? 'Loading settings…' : saving ? 'Saving…' : 'Save time zone'}
                </button>
            </div>
        </fieldset>
        {#if message}<p class="notice {tone}" role="status">{message}</p>{/if}
        {#if !config && !loading}
            <button class="button secondary" type="button" onclick={loadConfig} {disabled}>
                Reload time zone
            </button>
        {/if}
    </form>
</Panel>
