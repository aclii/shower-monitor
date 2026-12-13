<script lang="ts">
    import { onMount } from 'svelte';
    import Panel from './Panel.svelte';
    import Field from './Field.svelte';
    import { errorMessage, requestJson } from '../api';
    import type { BeepConfig, Tone } from '../types';

    let draft = $state({
        after_litres: undefined as number | undefined,
        count: undefined as number | undefined,
        volume: undefined as number | undefined,
        session_start_chime: false,
        session_end_chime: false,
    });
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
            draft = await requestJson<BeepConfig>('/api/beep/config', { signal: lifetime.signal });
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
        if (!configLoaded || saving || !form.reportValidity()) return;
        saving = true;
        message = '';
        try {
            await requestJson<{ message: string }>('/api/beep/config', {
                fields: {
                    after_litres: String(draft.after_litres),
                    count: String(draft.count),
                    volume: String(draft.volume),
                    session_start_chime: draft.session_start_chime ? '1' : '0',
                    session_end_chime: draft.session_end_chime ? '1' : '0',
                },
                signal: lifetime.signal,
            });
            message = 'Beep settings saved.';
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

<Panel title="Water-use sounds" description="Volume reminders and session chimes" icon="speaker">
    <form bind:this={form} onsubmit={save} aria-label="Water-use sounds">
        <fieldset disabled={!configLoaded || configLoading || saving}>
            <div class="form-grid">
                <Field
                    id="beep-litres"
                    label="Beep every (litres)"
                    hint="0 disables volume reminders; up to 1,000,000 L."
                    wide
                >
                    <input
                        id="beep-litres"
                        name="after_litres"
                        type="number"
                        min={0}
                        max={1000000}
                        step={1}
                        required
                        bind:value={draft.after_litres}
                        aria-describedby="beep-litres-hint"
                    />
                </Field>
                <Field id="beep-count" label="Beeps per alert" hint="1–5 beeps">
                    <input
                        id="beep-count"
                        name="count"
                        type="number"
                        min={1}
                        max={5}
                        step={1}
                        required
                        bind:value={draft.count}
                        aria-describedby="beep-count-hint"
                    />
                </Field>
                <Field
                    id="beep-volume"
                    label="Beep volume (%)"
                    hint="0–100%; 0 silences beeps and chimes."
                >
                    <input
                        id="beep-volume"
                        name="volume"
                        type="number"
                        min={0}
                        max={100}
                        step={1}
                        required
                        bind:value={draft.volume}
                        aria-describedby="beep-volume-hint"
                    />
                </Field>
            </div>
            <div class="form-divider"></div>
            <div class="chime-options">
                <label class="checkbox-row" for="session-start-chime">
                    <input
                        id="session-start-chime"
                        name="session_start_chime"
                        type="checkbox"
                        bind:checked={draft.session_start_chime}
                    />Play ascending chime when a water session starts
                </label>
                <label class="checkbox-row" for="session-end-chime">
                    <input
                        id="session-end-chime"
                        name="session_end_chime"
                        type="checkbox"
                        bind:checked={draft.session_end_chime}
                    />Play descending chime when a water session ends
                </label>
                <p class="form-hint">Session chimes use the beep volume setting above.</p>
            </div>
            <div class="form-actions">
                <button class="button primary" type="submit">
                    {configLoading
                        ? 'Loading settings…'
                        : saving
                          ? 'Saving…'
                          : 'Save beep settings'}
                </button>
            </div>
        </fieldset>
        {#if message}<p class="notice {tone}" role="status">{message}</p>{/if}
        {#if !configLoaded && !configLoading}
            <button class="button secondary" type="button" onclick={loadConfig}>
                Reload beep settings
            </button>
        {/if}
    </form>
</Panel>
