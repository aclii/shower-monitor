<script lang="ts">
    import { onMount } from 'svelte';
    import Panel from './Panel.svelte';
    import Field from './Field.svelte';
    import { errorMessage, requestJson } from '../api';
    import type { Theme, Tone } from '../types';

    let { disabled = false, onSaved }: { disabled?: boolean; onSaved: (theme: Theme) => void } =
        $props();
    let theme = $state<Theme>('light');
    let loaded = $state(false);
    let loading = $state(true);
    let saving = $state(false);
    let message = $state('');
    let tone = $state<Tone>('ok');
    const lifetime = new AbortController();

    async function loadConfig() {
        loading = true;
        message = '';
        try {
            const config = await requestJson<{ theme: Theme }>('/api/ui/theme', {
                signal: lifetime.signal,
            });
            theme = config.theme;
            loaded = true;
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
        if (disabled || !loaded || saving) return;
        saving = true;
        message = '';
        try {
            const config = await requestJson<{ theme: Theme }>('/api/ui/theme', {
                fields: { theme },
                signal: lifetime.signal,
            });
            theme = config.theme;
            onSaved(theme);
            message = 'Theme saved. The device display is updating.';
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

<Panel title="UI theme" description="Match your enclosure color" icon="sun">
    <form onsubmit={save} aria-label="UI theme">
        <fieldset disabled={disabled || !loaded || loading || saving}>
            <Field
                id="ui-theme"
                label="Theme"
                hint="Applies to the device display and this portal."
            >
                <select id="ui-theme" bind:value={theme} aria-describedby="ui-theme-hint">
                    <option value="light">Light</option>
                    <option value="dark">Dark</option>
                </select>
            </Field>
            <div class="form-actions">
                <button class="button primary" type="submit">
                    {loading ? 'Loading settings…' : saving ? 'Saving…' : 'Save theme'}
                </button>
            </div>
        </fieldset>
        {#if message}<p class="notice {tone}" role="status">{message}</p>{/if}
        {#if !loaded && !loading}
            <button class="button secondary" type="button" onclick={loadConfig} {disabled}>
                Reload theme
            </button>
        {/if}
    </form>
</Panel>
