export type Theme = 'light' | 'dark';

export interface TimezoneConfig {
    zone: number;
    zones: { id: number; name: string }[];
}

export interface DeviceConfig {
    name: string;
    version: string;
    theme: Theme;
    location: string;
    location_max_bytes: number;
    defaults: {
        mqtt_host: string;
        mqtt_port: number;
        ha_device_name: string;
    };
}

export interface NetworkStatus {
    setup_ap_active: boolean;
    station_connected: boolean;
    station_ip: string;
    ssid_set: boolean;
    password_set: boolean;
}

export interface MeterStatus {
    configured: boolean;
    connected: boolean;
    subscribed: boolean;
    have_reading: boolean;
    total_litres: number | null;
    reading_age_seconds: number | null;
    last_error: string;
}

export interface MeterConfig {
    host: string;
    port: number;
    topic: string;
    username: string;
    password_set: boolean;
    value_key: string;
    session_topic: string;
    ha_device_name: string;
    unit: 'L' | 'm3';
}

export interface BatteryStatus {
    uncorrected_mv: number;
    corrected_mv: number;
    gain_ppm: number;
    percent: number;
}

export interface BatteryCalibration {
    measured_mv: number;
    meter_mv: number;
    corrected_mv: number;
    gain_ppm: number;
}

export interface LightConfig {
    configured: boolean;
    light_off_threshold_raw: number;
    light_on_threshold_raw: number;
    wake_interval_seconds: number;
    hysteresis_percent: number;
}

export interface LightReading {
    average_raw: number;
    minimum_raw: number;
    maximum_raw: number;
    light_on: boolean | null;
}

export interface LastSession {
    have_session: boolean;
    completed_at: string | null;
    duration_seconds: number | null;
    litres: number | null;
}

export interface SessionTiming {
    meter_check_interval_seconds: number;
    sound_check_interval_seconds: number;
    quiet_checks_to_end: number;
    meter_idle_timeout_seconds: number;
}

export interface SessionTimingConfig extends SessionTiming {
    defaults: SessionTiming;
}

export interface BeepConfig {
    after_litres: number;
    count: number;
    volume: number;
    session_start_chime: boolean;
    session_end_chime: boolean;
}

export interface Resource<T> {
    data: T | null;
    error: string | null;
    loading: boolean;
}

export type Tone = 'ok' | 'warning' | 'error' | 'muted';

export interface StatusText {
    text: string;
    tone: Tone;
}
