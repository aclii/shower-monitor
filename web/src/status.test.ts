import { describe, expect, it } from 'vitest';
import { brokerFieldError, formatDuration, formatLitres, meterState, networkState } from './status';
import type { MeterStatus } from './types';

const reading: MeterStatus = {
    configured: true,
    connected: true,
    subscribed: true,
    have_reading: true,
    total_litres: 236328.995,
    reading_age_seconds: 8,
    last_error: '',
};

describe('MQTT status placement', () => {
    it.each([
        'broker_error',
        'authentication_failed',
        'not_authorized',
        'broker_unavailable',
        'connection_refused',
        'client_init_failed',
        'client_start_failed',
        'future_error',
    ])('puts %s in broker status', (last_error) => {
        const state = meterState({ ...reading, last_error });
        expect(state.broker.tone).toBe('error');
        expect(state.summary).toEqual({ text: 'Error', tone: 'error' });
        expect(state.broker.text).not.toContain(last_error);
        expect(state.topic.text).toBe('Subscribed');
        expect(state.readingError).toBeNull();
    });
    it('keeps a rejected subscription in topic status', () => {
        const state = meterState({ ...reading, subscribed: false, last_error: 'subscribe_failed' });
        expect(state.broker.text).toBe('Connected');
        expect(state.topic.text).toMatch(/Subscription failed/);
        expect(state.summary).toEqual({ text: 'Error', tone: 'error' });
        expect(state.readingError).toBeNull();
    });
    it.each(['invalid_payload', 'invalid_payload_or_unit'])(
        'keeps %s beside the reading',
        (last_error) => {
            const state = meterState({ ...reading, last_error });
            expect(state.readingError).toMatch(/Invalid/);
            expect(state.summary).toEqual({ text: 'Error', tone: 'error' });
            expect(state.broker.text).toBe('Connected');
            expect(state.topic.text).toBe('Subscribed');
        },
    );
    it('handles unconfigured and unavailable devices', () => {
        expect(meterState(null).broker.text).toBe('Unavailable');
        expect(
            meterState({ ...reading, configured: false, last_error: 'not_configured' }).broker.text,
        ).toBe('Not configured');
        expect(networkState(null).text).toBe('Unavailable');
    });
});

describe('collective MQTT summary', () => {
    it.each([
        [{}, 'Connected', 'ok'],
        [{ configured: false, last_error: 'not_configured' }, 'Not configured', 'muted'],
        [{ connected: false, subscribed: false }, 'Disconnected', 'warning'],
        [{ subscribed: false }, 'Not subscribed', 'warning'],
        [{ have_reading: false }, 'No reading yet', 'warning'],
        [{ last_error: 'connecting' }, 'Connecting…', 'warning'],
        [{ last_error: 'waiting_for_network' }, 'Waiting for Home Wi-Fi', 'warning'],
    ] as const)('summarizes %j as %s', (overrides, text, tone) => {
        expect(meterState({ ...reading, ...overrides }).summary).toEqual({ text, tone });
    });
    it('reports an unreachable status endpoint', () => {
        expect(meterState(null).summary).toEqual({ text: 'Unavailable', tone: 'muted' });
    });
});

describe('whole-litre display', () => {
    it.each([
        [0, '0'],
        [1234.49, '1,234'],
        [1234.5, '1,235'],
        [236328.995, '236,329'],
    ])('formats %s L as %s', (value, expected) => {
        expect(formatLitres(Number(value))).toBe(expected);
    });
});

describe('session duration display', () => {
    it.each([
        [0, '0 s'],
        [59, '59 s'],
        [60, '1 min 0 s'],
        [489, '8 min 9 s'],
        [3600, '1 h 0 min 0 s'],
        [3723, '1 h 2 min 3 s'],
        [90061, '25 h 1 min 1 s'],
    ])('formats %s seconds as %s', (seconds, expected) => {
        expect(formatDuration(Number(seconds))).toBe(expected);
    });
});

describe('form validation', () => {
    it.each(['homeassistant.local', '192.168.1.12', '2001:db8::1', '[2001:db8::1]', ''])(
        'accepts broker host %s',
        (value) => expect(brokerFieldError('host', value)).toBe(''),
    );
    it.each(['mqtt://broker', 'my broker', 'broker/path'])(
        'rejects invalid broker host %s',
        (value) => expect(brokerFieldError('host', value)).not.toBe(''),
    );
    it('distinguishes state filters from publish topics', () => {
        expect(brokerFieldError('topic', 'water/+/reading')).toBe('');
        expect(brokerFieldError('session_topic', 'water/+/reading')).not.toBe('');
        expect(brokerFieldError('topic', 'water reading')).not.toBe('');
        expect(brokerFieldError('value_key', '"state"')).not.toBe('');
    });
});
