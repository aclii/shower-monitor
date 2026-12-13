<script lang="ts">
    import { onMount } from 'svelte';
    import Panel from './Panel.svelte';
    import Field from './Field.svelte';
    import { errorMessage, requestJson } from '../api';
    import type { DeviceConfig, Tone } from '../types';

    let {
        device,
        disabled = false,
        onSaved,
    }: {
        device: DeviceConfig;
        disabled?: boolean;
        onSaved: (config: DeviceConfig) => void;
    } = $props();
    let location = $state('');
    let saving = $state(false);
    let message = $state('');
    let tone = $state<Tone>('ok');
    let form: HTMLFormElement;
    const lifetime = new AbortController();

    async function save(event: SubmitEvent) {
        event.preventDefault();
        if (disabled || saving) return;
        const value = location.trim();
        const input = form.elements.namedItem('location') as HTMLInputElement;
        input.setCustomValidity(
            new TextEncoder().encode(value).length > device.location_max_bytes
                ? `Location must use at most ${device.location_max_bytes} UTF-8 bytes.`
                : /[\x00-\x1f\x7f-\x9f]/.test(value)
                  ? 'Location cannot contain control characters.'
                  : '',
        );
        if (!form.reportValidity()) return;
        saving = true;
        message = '';
        try {
            const config = await requestJson<DeviceConfig>('/api/device/location', {
                fields: { location: value },
                signal: lifetime.signal,
            });
            location = config.location;
            onSaved(config);
            message =
                'Location saved. Reconnect Wi-Fi or restart to advertise the updated network name.';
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
        location = device.location;
        return () => lifetime.abort();
    });
</script>

<Panel title="Location" description="Identify this device around your home" icon="location">
    <form bind:this={form} onsubmit={save} aria-label="Device location">
        <p class="form-intro">
            Shown in the portal header. Added to the default Home Assistant and network names unless
            you set a custom Home Assistant device name.
        </p>
        <fieldset disabled={disabled || saving}>
            <Field
                id="device-location"
                label="Location (optional)"
                hint="Leave blank to clear the location."
            >
                <input
                    id="device-location"
                    name="location"
                    type="text"
                    maxlength={device.location_max_bytes}
                    bind:value={location}
                    aria-describedby="device-location-hint"
                    oninput={(event) => event.currentTarget.setCustomValidity('')}
                />
            </Field>
            <div class="form-actions">
                <button class="button primary" type="submit">
                    {saving ? 'Saving…' : 'Save location'}
                </button>
            </div>
        </fieldset>
        {#if message}<p class="notice {tone}" role="status">{message}</p>{/if}
    </form>
</Panel>
