<script lang="ts">
    import type { Tone } from '../types';
    let { text, tone = 'muted' }: { text: string; tone?: Tone } = $props();
</script>

<span class="badge {tone}"><span class="status-dot"></span>{text}</span>
