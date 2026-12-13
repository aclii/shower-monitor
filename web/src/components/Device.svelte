<script lang="ts">
    import TimezonePanel from './TimezonePanel.svelte';
    import ThemePanel from './ThemePanel.svelte';
    import FirmwarePanel from './FirmwarePanel.svelte';
    import LocationPanel from './LocationPanel.svelte';
    import type { DeviceConfig, Theme } from '../types';
    let {
        device,
        updating,
        onThemeSaved,
        onTimeSaved,
        onUpdating,
        onLocationSaved,
    }: {
        device: DeviceConfig;
        updating: boolean;
        onThemeSaved: (theme: Theme) => void;
        onTimeSaved: () => void;
        onUpdating: (updating: boolean) => void;
        onLocationSaved: (config: DeviceConfig) => void;
    } = $props();
</script>

<div class="device-settings">
    <LocationPanel {device} disabled={updating} onSaved={onLocationSaved} />
    <div class="details-grid">
        <TimezonePanel disabled={updating} onSaved={onTimeSaved} />
        <ThemePanel disabled={updating} onSaved={onThemeSaved} />
    </div>
    <FirmwarePanel version={device.version} {onUpdating} />
</div>
