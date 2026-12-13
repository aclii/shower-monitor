import { expect, type Page } from '@playwright/test';
import type {
    BatteryStatus,
    BeepConfig,
    LastSession,
    LightConfig,
    SessionTiming,
    SessionTimingConfig,
    Theme,
    TimezoneConfig,
} from '../src/types';

export async function installDevice(
    page: Page,
    options: {
        brokerError?: string;
        savedWifi?: boolean;
        failConfig?: boolean;
        lightOn?: boolean | null;
        haveReading?: boolean;
        setupApActive?: boolean;
        stationConnected?: boolean;
        lastSession?: LastSession;
        failSession?: boolean;
        lightConfig?: LightConfig;
        failLightConfig?: boolean;
        sessionTiming?: SessionTimingConfig;
        beepConfig?: BeepConfig;
        timezone?: TimezoneConfig;
        theme?: Theme;
        location?: string;
        haDeviceName?: string;
        sessionTopic?: string;
        readFailures?: Record<string, string>;
    } = {},
) {
    const posts: { path: string; fields: Record<string, string> }[] = [];
    const gets: string[] = [];
    const uploads: Buffer[] = [];
    const timezone: TimezoneConfig = options.timezone ?? {
        zone: 1,
        zones: [
            { id: 0, name: 'UTC' },
            { id: 1, name: 'United Kingdom (GMT/BST)' },
            { id: 11, name: 'Japan (JST)' },
        ],
    };
    let theme = options.theme;
    let location = options.location ?? '';
    const readFailures = new Map(Object.entries(options.readFailures ?? {}));
    const sessionTiming: SessionTimingConfig = options.sessionTiming ?? {
        meter_check_interval_seconds: 20,
        sound_check_interval_seconds: 10,
        quiet_checks_to_end: 3,
        meter_idle_timeout_seconds: 120,
        defaults: {
            meter_check_interval_seconds: 15,
            sound_check_interval_seconds: 15,
            quiet_checks_to_end: 4,
            meter_idle_timeout_seconds: 60,
        },
    };
    const beepConfig: BeepConfig = options.beepConfig ?? {
        after_litres: 25,
        count: 3,
        volume: 65,
        session_start_chime: false,
        session_end_chime: true,
    };
    let lastError = options.brokerError || '';
    let lightOn = options.lightOn === undefined ? true : options.lightOn;
    let networkUnavailable = false;
    let lightUnavailable = false;
    let lightConfigUnavailable = options.failLightConfig ?? false;
    let lightAverage = 422;
    const postFailures = new Map<string, string>();
    const battery: BatteryStatus = {
        uncorrected_mv: 4000,
        corrected_mv: 4100,
        gain_ppm: 1025000,
        percent: 87,
    };
    const lightConfig: LightConfig = options.lightConfig ?? {
        configured: true,
        light_off_threshold_raw: 100,
        light_on_threshold_raw: 900,
        hysteresis_percent: 15,
        wake_interval_seconds: 30,
    };
    let sessionUnavailable = options.failSession ?? false;
    let lastSession: LastSession = options.lastSession ?? {
        have_session: true,
        completed_at: '01 Dec 2026  09:15',
        duration_seconds: 489,
        litres: 73,
    };
    const network = {
        setup_ap_active: options.setupApActive ?? true,
        station_connected: options.stationConnected ?? true,
        station_ip: '192.168.1.25',
        ssid_set: options.savedWifi ?? true,
        password_set: options.savedWifi ?? true,
    };
    const config = {
        host: 'homeassistant.local',
        port: 1883,
        topic: 'water/total',
        username: 'mqtt',
        password_set: true,
        value_key: '',
        session_topic: options.sessionTopic ?? '',
        ha_device_name: options.haDeviceName ?? '',
        unit: 'L',
    };
    await page.route('**/api/**', async (route) => {
        const request = route.request(),
            path = new URL(request.url()).pathname;
        if (request.method() === 'GET') gets.push(path);
        let body: unknown,
            status = 200;
        if (request.method() === 'POST' && path === '/api/firmware') {
            uploads.push(request.postDataBuffer() ?? Buffer.alloc(0));
            status = postFailures.has(path) ? 400 : 200;
            body = { message: postFailures.get(path) ?? 'Firmware installed. Restarting…' };
        } else if (request.method() === 'POST') {
            const fields = Object.fromEntries(new URLSearchParams(request.postData() || ''));
            posts.push({ path, fields });
            if (postFailures.has(path)) {
                status = 500;
                body = { message: postFailures.get(path) };
            } else if (path === '/api/battery/calibrate') {
                battery.corrected_mv = Number(fields.meter_mv);
                battery.gain_ppm = Math.round(
                    (battery.corrected_mv * 1000000) / battery.uncorrected_mv,
                );
                body = {
                    measured_mv: battery.uncorrected_mv,
                    meter_mv: Number(fields.meter_mv),
                    corrected_mv: battery.corrected_mv,
                    gain_ppm: battery.gain_ppm,
                };
            } else if (path === '/api/battery/reset') {
                battery.corrected_mv = battery.uncorrected_mv;
                battery.gain_ppm = 1000000;
                body = { gain_ppm: battery.gain_ppm };
            } else if (path === '/api/light/config') {
                Object.assign(lightConfig, {
                    configured: true,
                    light_off_threshold_raw: Number(fields.off_raw),
                    light_on_threshold_raw: Number(fields.on_raw),
                    hysteresis_percent: Number(fields.hysteresis_percent),
                    wake_interval_seconds: Number(fields.wake_interval_seconds),
                });
                body = {
                    message:
                        'Light settings saved in NVS; new thresholds, hysteresis, and interval apply the next time light standby is armed.',
                };
            } else if (path === '/api/session/timing') {
                for (const key of Object.keys(sessionTiming.defaults) as (keyof SessionTiming)[])
                    sessionTiming[key] =
                        fields[key] === '' ? sessionTiming.defaults[key] : Number(fields[key]);
                body = {
                    message: 'Session timings saved in NVS; they apply to the next water session.',
                };
            } else if (path === '/api/beep/config') {
                Object.assign(beepConfig, {
                    after_litres: Number(fields.after_litres),
                    count: Number(fields.count),
                    volume: Number(fields.volume),
                    session_start_chime: fields.session_start_chime === '1',
                    session_end_chime: fields.session_end_chime === '1',
                });
                body = { message: 'Beep settings saved in NVS.' };
            } else if (path === '/api/device/location') {
                location = fields.location.trim();
                body = {
                    name: 'Shower Monitor',
                    version: '1.2.3',
                    theme: theme ?? 'light',
                    location,
                    location_max_bytes: 30,
                    defaults: {
                        mqtt_host: 'homeassistant.local',
                        mqtt_port: 1883,
                        ha_device_name: `Shower Monitor${location ? ` - ${location}` : ''}`,
                    },
                };
            } else if (path === '/api/timezone') {
                timezone.zone = Number(fields.zone);
                body = {
                    message: 'Time zone saved; local time and daylight saving rules are active.',
                };
            } else if (path === '/api/ui/theme') {
                theme = fields.theme as Theme;
                body = { theme };
            } else if (path === '/api/wifi') {
                body = { message: 'Home Wi-Fi settings saved.' };
                network.ssid_set = true;
            } else {
                Object.assign(config, fields, {
                    host: fields.host || 'homeassistant.local',
                    port: Number(fields.port) || 1883,
                });
                body = { message: 'Home Assistant settings saved.' };
            }
        } else if (readFailures.has(path)) {
            status = 500;
            body = { message: readFailures.get(path) };
        } else if (path === '/api/timezone') body = timezone;
        else if (path === '/api/ui/theme')
            body = {
                theme:
                    theme ??
                    (new URL(page.url()).searchParams.get('theme') === 'dark' ? 'dark' : 'light'),
            };
        else if (path === '/api/session/timing') body = sessionTiming;
        else if (path === '/api/beep/config') body = beepConfig;
        else if (path === '/api/network') {
            if (networkUnavailable) {
                status = 500;
                body = { message: 'Network status unavailable' };
            } else body = network;
        } else if (path === '/api/session/last') {
            if (sessionUnavailable) {
                status = 500;
                body = { message: 'Could not load the last water session. Try again.' };
            } else body = lastSession;
        } else if (path === '/api/meter/status')
            body = {
                configured: true,
                connected:
                    !lastError ||
                    lastError.startsWith('invalid_') ||
                    lastError === 'subscribe_failed',
                subscribed: !lastError || lastError.startsWith('invalid_'),
                have_reading: options.haveReading ?? true,
                total_litres: 236328.995,
                reading_age_seconds: 8,
                last_error: lastError,
            };
        else if (path === '/api/meter/config') {
            if (options.failConfig) {
                status = 500;
                body = { message: 'Settings unavailable' };
            } else body = config;
        } else if (path === '/api/battery') body = battery;
        else if (path === '/api/light/config') {
            if (lightConfigUnavailable) {
                status = 500;
                body = { message: 'Could not load light settings. Reload the page.' };
            } else body = lightConfig;
        } else if (path === '/api/light') {
            if (lightUnavailable) {
                status = 500;
                body = {
                    message: 'Could not read the light sensor. Check its connection and try again.',
                };
            } else
                body = {
                    average_raw: lightAverage,
                    minimum_raw: Math.max(0, lightAverage - 7),
                    maximum_raw: Math.min(4095, lightAverage + 12),
                    light_on: lightOn,
                };
        } else return route.continue();
        await route.fulfill({ status, json: body });
    });
    return {
        posts,
        gets,
        uploads,
        setReadFailure(path: string, message: string | null) {
            if (message === null) readFailures.delete(path);
            else readFailures.set(path, message);
        },
        setError(value: string) {
            lastError = value;
        },
        setLightOn(value: boolean | null) {
            lightOn = value;
        },
        setLightAverage(value: number) {
            lightAverage = value;
        },
        setLightUnavailable(value: boolean) {
            lightUnavailable = value;
        },
        setLightConfigUnavailable(value: boolean) {
            lightConfigUnavailable = value;
        },
        setPostFailure(path: string, message: string | null) {
            if (message === null) postFailures.delete(path);
            else postFailures.set(path, message);
        },
        setNetwork(setupApActive: boolean, stationConnected: boolean) {
            network.setup_ap_active = setupApActive;
            network.station_connected = stationConnected;
        },
        setNetworkUnavailable(value: boolean) {
            networkUnavailable = value;
        },
        setLastSession(value: LastSession) {
            lastSession = value;
        },
        setSessionUnavailable(value: boolean) {
            sessionUnavailable = value;
        },
    };
}

export async function navigate(
    page: Page,
    name: 'Overview' | 'Connectivity' | 'Sensors' | 'Water session' | 'Device',
) {
    if (await page.getByRole('button', { name: 'Open navigation' }).isVisible())
        await page.getByRole('button', { name: 'Open navigation' }).click();
    await page
        .getByRole('navigation', { name: 'Main navigation' })
        .getByRole('link', { name, exact: true })
        .click();
    await expect(page.getByRole('heading', { name, exact: true })).toBeVisible();
}
