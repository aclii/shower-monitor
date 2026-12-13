<script lang="ts">
    import { onMount } from 'svelte';
    import Panel from './Panel.svelte';
    import Field from './Field.svelte';
    import { errorMessage } from '../api';
    import { firmwareFileError, uploadFirmware } from '../firmware';
    import type { Tone } from '../types';

    let { version, onUpdating }: { version: string; onUpdating: (updating: boolean) => void } =
        $props();
    let files = $state<FileList>();
    let uploading = $state(false);
    let installed = $state(false);
    let progress = $state(0);
    let message = $state('');
    let tone = $state<Tone>('ok');
    const lifetime = new AbortController();

    async function install(event: SubmitEvent) {
        event.preventDefault();
        if (uploading || installed) return;
        const file = files?.[0];
        const validation = firmwareFileError(file);
        if (validation || !file) {
            message = validation ?? '';
            tone = 'error';
            return;
        }
        if (
            !confirm(
                `Install ${file.name} and restart the device? Keep it powered during the update.`,
            )
        )
            return;
        uploading = true;
        progress = 0;
        message = '';
        onUpdating(true);
        try {
            await uploadFirmware(file, (percent) => (progress = percent), lifetime.signal);
            installed = true;
            message =
                'Firmware installed. The device is restarting. Reload the portal once it is ready.';
            tone = 'ok';
        } catch (error) {
            if (!lifetime.signal.aborted) {
                message = errorMessage(error);
                tone = 'error';
                onUpdating(false);
            }
        } finally {
            uploading = false;
        }
    }

    onMount(() => {
        const warnBeforeLeaving = (event: BeforeUnloadEvent) => {
            if (uploading) {
                event.preventDefault();
                event.returnValue = '';
            }
        };
        window.addEventListener('beforeunload', warnBeforeLeaving);
        return () => {
            window.removeEventListener('beforeunload', warnBeforeLeaving);
            lifetime.abort();
        };
    });
</script>

<Panel title="Firmware update" description="Install a release over Wi-Fi" icon="upload">
    <form onsubmit={install} aria-label="Firmware update">
        <p class="form-intro">
            Currently running <strong>v{version}</strong>. Updates keep your saved settings and
            calibrations.
        </p>
        <p class="form-intro">
            Open this portal in your normal browser, such as Safari or Chrome, for firmware updates.
            The automatic Wi-Fi setup window may not support file selection.
        </p>
        <fieldset disabled={uploading || installed}>
            <Field
                id="firmware-file"
                label="Firmware file"
                hint="Choose firmware.bin for a stock board, or firmware-switched-i2c.bin for switched I2C pull-ups. Initial images are for USB installation only."
            >
                <input
                    id="firmware-file"
                    type="file"
                    accept=".bin,application/octet-stream"
                    bind:files
                    aria-describedby="firmware-file-hint"
                />
            </Field>
            <p class="firmware-power-note">
                Keep the device powered and this tab open until installation completes. It will
                restart automatically.
            </p>
            <div class="form-actions">
                <button class="button primary" type="submit">
                    {uploading ? 'Installing…' : installed ? 'Installed' : 'Install firmware'}
                </button>
            </div>
        </fieldset>
        {#if uploading || installed}
            <div class="firmware-progress">
                <progress max="100" value={installed ? 100 : progress} aria-label="Firmware upload"
                ></progress>
                <p role="status">
                    {installed
                        ? 'Upload complete'
                        : progress === 100
                          ? 'Upload complete. Validating and installing…'
                          : `Uploading firmware… ${progress}%`}
                </p>
            </div>
        {/if}
        {#if message}<p class="notice {tone}" role="status">{message}</p>{/if}
        {#if installed}
            <button class="button secondary" type="button" onclick={() => location.reload()}>
                Reload portal
            </button>
        {/if}
    </form>
</Panel>
