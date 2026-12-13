import type { MeterStatus, NetworkStatus, StatusText } from './types';

export function networkState(network: NetworkStatus | null): StatusText {
    if (!network) return { text: 'Unavailable', tone: 'muted' };
    return network.station_connected
        ? { text: 'Connected', tone: 'ok' }
        : { text: 'Disconnected', tone: 'warning' };
}

/** Keep MQTT failures beside the status they describe; retain the last valid reading. */
export function meterState(meter: MeterStatus | null): {
    summary: StatusText;
    broker: StatusText;
    topic: StatusText;
    readingError: string | null;
} {
    if (!meter) {
        return {
            summary: { text: 'Unavailable', tone: 'muted' },
            broker: { text: 'Unavailable', tone: 'muted' },
            topic: { text: 'Unavailable', tone: 'muted' },
            readingError: null,
        };
    }
    const state = {
        broker: {
            text: !meter.configured
                ? 'Not configured'
                : meter.connected
                  ? 'Connected'
                  : 'Disconnected',
            tone: (!meter.configured
                ? 'muted'
                : meter.connected
                  ? 'ok'
                  : 'warning') as StatusText['tone'],
        },
        topic: {
            text: !meter.configured
                ? 'Not configured'
                : meter.subscribed
                  ? 'Subscribed'
                  : meter.connected
                    ? 'Not subscribed'
                    : 'Waiting for broker',
            tone: (!meter.configured
                ? 'muted'
                : meter.subscribed
                  ? 'ok'
                  : 'warning') as StatusText['tone'],
        },
        readingError: null as string | null,
    };
    switch (meter.last_error) {
        case '':
        case 'not_configured':
            break;
        case 'connecting':
            state.broker = { text: 'Connecting…', tone: 'warning' };
            break;
        case 'waiting_for_network':
            state.broker = { text: 'Waiting for Home Wi-Fi', tone: 'warning' };
            break;
        case 'subscribe_failed':
            state.topic = {
                text: 'Subscription failed; check topic and permissions',
                tone: 'error',
            };
            break;
        case 'invalid_payload':
            state.readingError = 'Invalid MQTT payload';
            break;
        case 'invalid_payload_or_unit':
            state.readingError =
                'Invalid reading or unsupported unit; check the JSON reading field and meter payload';
            break;
        default: {
            const messages: Record<string, string> = {
                broker_error: 'Connection failed; check broker settings',
                authentication_failed: 'Authentication failed; check username and password',
                not_authorized: 'Access denied; check credentials and broker permissions',
                broker_unavailable: 'Broker unavailable; retrying',
                connection_refused: 'Connection refused; check broker settings',
                client_init_failed: 'Could not initialize MQTT client',
                client_start_failed: 'Could not start MQTT client',
            };
            state.broker = {
                text: messages[meter.last_error] || 'MQTT error; check broker settings',
                tone: 'error',
            };
        }
    }
    let summary: StatusText = { text: 'Connected', tone: 'ok' };
    if (state.broker.tone === 'error' || state.topic.tone === 'error' || state.readingError) {
        summary = { text: 'Error', tone: 'error' };
    } else if (!meter.configured || state.broker.tone !== 'ok') {
        summary = state.broker;
    } else if (!meter.subscribed) {
        summary = { text: 'Not subscribed', tone: 'warning' };
    } else if (!meter.have_reading) {
        summary = { text: 'No reading yet', tone: 'warning' };
    }
    return { ...state, summary };
}

export function formatLitres(value: number): string {
    return value.toLocaleString('en-GB', { maximumFractionDigits: 0 });
}

export function formatDuration(seconds: number): string {
    const hours = Math.floor(seconds / 3600);
    const minutes = Math.floor((seconds % 3600) / 60);
    const remainder = seconds % 60;
    return [hours ? `${hours} h` : '', hours || minutes ? `${minutes} min` : '', `${remainder} s`]
        .filter(Boolean)
        .join(' ');
}

export function brokerFieldError(field: string, value: string): string {
    if (field === 'host' && /[^a-zA-Z0-9.:[\]-]/.test(value))
        return 'Enter a broker IP or hostname without mqtt://, spaces, or a path.';
    if (field === 'topic' && /[\s\x00-\x1f\x7f]/.test(value))
        return 'Water meter MQTT state topic cannot contain spaces or control characters.';
    if (field === 'session_topic' && /[\s+#\x00-\x1f\x7f]/.test(value))
        return 'Water session data topic cannot contain spaces, +, or #.';
    if (field === 'value_key' && /[\x00-\x1f\x7f"\\]/.test(value))
        return 'JSON reading field cannot contain control characters, double quotes, or backslashes.';
    if (field === 'ha_device_name' && /[\x00-\x1f\x7f]/.test(value))
        return 'Home Assistant device name cannot contain control characters.';
    return '';
}
