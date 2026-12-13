<script lang="ts">
    import BatteryPanel from './BatteryPanel.svelte';
    import LightPanel from './LightPanel.svelte';
    import type { BatteryStatus, LightReading, Resource } from '../types';

    let {
        battery,
        light,
        onSaved,
    }: {
        battery: Resource<BatteryStatus>;
        light: Resource<LightReading>;
        onSaved: () => void;
    } = $props();
</script>

<div class="details-grid">
    <BatteryPanel {battery} {onSaved} />
    <LightPanel {light} {onSaved} />
</div>
