<script lang="ts">
    import type { Snippet } from 'svelte';
    let {
        id,
        label,
        hint,
        children,
        wide = false,
    }: { id: string; label: string; hint?: string; children: Snippet; wide?: boolean } = $props();
</script>

<div class:wide class="field">
    <label for={id}>{label}</label>
    {@render children()}
    {#if hint}<small id="{id}-hint">{hint}</small>{/if}
</div>
