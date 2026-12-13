<script lang="ts">
    import type { Snippet } from 'svelte';
    import Icon, { type IconName } from './Icon.svelte';
    let {
        title,
        description,
        icon,
        children,
    }: {
        title: string;
        description?: string;
        icon: IconName;
        children: Snippet;
    } = $props();
</script>

<section class="panel">
    <header class="panel-header">
        <span class="panel-icon" class:brand-icon={icon === 'home-assistant'}>
            <Icon name={icon} />
        </span>
        <div class="panel-heading">
            <h2>{title}</h2>
            {#if description}<p>{description}</p>{/if}
        </div>
    </header>
    <div class="panel-body">{@render children()}</div>
</section>
