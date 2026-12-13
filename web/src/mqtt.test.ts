import { describe, expect, it } from 'vitest';
import { suggestedSessionTopic } from './mqtt';
import { brokerFieldError } from './status';

describe('location-based session topics', () => {
    it.each([
        ['', 'shower_monitor/session'],
        ['Ground floor', 'shower_monitor_ground_floor/session'],
        ['Upstairs', 'shower_monitor_upstairs/session'],
        ['  First / floor + bath #1  ', 'shower_monitor_first_floor_bath_1/session'],
        ['Étage 1', 'shower_monitor_étage_1/session'],
        ['浴室', 'shower_monitor_浴室/session'],
        ['---', 'shower_monitor/session'],
    ])('suggests a valid publish topic for %j', (location, expected) => {
        const topic = suggestedSessionTopic(location);
        expect(topic).toBe(expected);
        expect(brokerFieldError('session_topic', topic)).toBe('');
    });
});
