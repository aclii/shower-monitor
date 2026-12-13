/** Suggest a topic using lowercase location words separated by underscores. */
export function suggestedSessionTopic(location: string): string {
    const suffix = location
        .normalize('NFKC')
        .toLowerCase()
        .replace(/[^\p{L}\p{N}]+/gu, '_')
        .replace(/^_+|_+$/g, '');
    return `shower_monitor${suffix ? `_${suffix}` : ''}/session`;
}
