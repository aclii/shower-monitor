<script lang="ts">
    import { onMount } from 'svelte';
    import Panel from './Panel.svelte';
    import Badge from './Badge.svelte';
    import Field from './Field.svelte';
    import { errorMessage, requestJson } from '../api';
    import { suggestedSessionTopic } from '../mqtt';
    import { brokerFieldError, formatLitres, meterState, networkState } from '../status';
    import type {
        DeviceConfig,
        MeterConfig,
        MeterStatus,
        NetworkStatus,
        Resource,
        Tone,
    } from '../types';

    let {
        device,
        network,
        meter,
        onSaved,
    }: {
        device: DeviceConfig;
        network: Resource<NetworkStatus>;
        meter: Resource<MeterStatus>;
        onSaved: () => void;
    } = $props();
    const wifi = $derived(networkState(network.error ? null : network.data));
    const mqtt = $derived(meterState(meter.error ? null : meter.data));
    const sessionTopicSuggestion = $derived(suggestedSessionTopic(device.location));
    let ssid = $state('');
    let wifiPassword = $state('');
    let clearWifiPassword = $state(false);
    let savingWifi = $state(false);
    let wifiMessage = $state('');
    let wifiTone = $state<Tone>('ok');
    let wifiForm: HTMLFormElement;
    let meterForm: HTMLFormElement;
    let configLoaded = $state(false);
    let configLoading = $state(true);
    let savingMeter = $state(false);
    let passwordSaved = $state(false);
    let meterMessage = $state('');
    let meterTone = $state<Tone>('ok');
    let clearBrokerPassword = $state(false);
    let draft = $state({
        host: '',
        port: undefined as number | undefined,
        username: '',
        password: '',
        topic: '',
        value_key: '',
        session_topic: '',
        ha_device_name: '',
    });
    const lifetime = new AbortController();

    function clearValidity(event: Event) {
        (event.currentTarget as HTMLInputElement).setCustomValidity('');
    }

    async function loadMeterConfig() {
        configLoading = true;
        try {
            const config = await requestJson<MeterConfig>('/api/meter/config', {
                signal: lifetime.signal,
            });
            draft = {
                host: config.host,
                port: config.port,
                username: config.username,
                password: '',
                topic: config.topic,
                value_key: config.value_key || '',
                session_topic: config.session_topic || '',
                ha_device_name: config.ha_device_name || '',
            };
            passwordSaved = config.password_set;
            clearBrokerPassword = false;
            configLoaded = true;
        } catch (error) {
            if (!lifetime.signal.aborted) {
                meterMessage = `Could not load Home Assistant settings. ${errorMessage(error)}`;
                meterTone = 'error';
            }
            configLoaded = false;
        } finally {
            configLoading = false;
        }
    }

    async function saveWifi(event: SubmitEvent) {
        event.preventDefault();
        const nameInput = wifiForm.elements.namedItem('ssid') as HTMLInputElement;
        const passwordInput = wifiForm.elements.namedItem('password') as HTMLInputElement;
        nameInput.setCustomValidity(
            new TextEncoder().encode(ssid).length > 32
                ? 'Network name must be at most 32 bytes.'
                : '',
        );
        const passwordBytes = new TextEncoder().encode(wifiPassword).length;
        passwordInput.setCustomValidity(
            !clearWifiPassword && passwordBytes !== 0 && (passwordBytes < 8 || passwordBytes > 63)
                ? 'Wi-Fi password must contain 8 to 63 bytes.'
                : '',
        );
        if (!wifiForm.reportValidity()) return;
        savingWifi = true;
        wifiMessage = '';
        try {
            const result = await requestJson<{ message: string }>('/api/wifi', {
                fields: {
                    ssid,
                    password: clearWifiPassword ? '' : wifiPassword,
                    clear_password: clearWifiPassword ? '1' : '0',
                },
                signal: lifetime.signal,
            });
            wifiMessage = result.message;
            wifiTone = 'ok';
            ssid = '';
            wifiPassword = '';
            clearWifiPassword = false;
            onSaved();
        } catch (error) {
            if (!lifetime.signal.aborted) {
                wifiMessage = errorMessage(error);
                wifiTone = 'error';
            }
        } finally {
            savingWifi = false;
        }
    }

    async function saveMeter(event: SubmitEvent) {
        event.preventDefault();
        for (const key of [
            'host',
            'topic',
            'session_topic',
            'value_key',
            'ha_device_name',
        ] as const) {
            const input = meterForm.elements.namedItem(key) as HTMLInputElement;
            input.setCustomValidity(brokerFieldError(key, draft[key]));
        }
        if (!meterForm.reportValidity()) return;
        savingMeter = true;
        meterMessage = '';
        try {
            const result = await requestJson<{ message: string }>('/api/meter/config', {
                fields: {
                    ...draft,
                    port: draft.port == null ? '' : String(draft.port),
                    password: clearBrokerPassword ? '' : draft.password,
                    clear_password: clearBrokerPassword ? '1' : '0',
                },
                signal: lifetime.signal,
            });
            meterMessage = result.message;
            meterTone = 'ok';
            draft.password = '';
            await loadMeterConfig();
            onSaved();
        } catch (error) {
            if (!lifetime.signal.aborted) {
                meterMessage = errorMessage(error);
                meterTone = 'error';
            }
        } finally {
            savingMeter = false;
        }
    }

    onMount(() => {
        void loadMeterConfig();
        return () => lifetime.abort();
    });
</script>

<div class="connectivity-stack">
    <Panel title="Home Wi-Fi" description="Use your home Wi-Fi after setup" icon="wifi">
        <div class="connection-strip">
            <div><span class="label-small">Status</span><Badge {...wifi} /></div>
            <div>
                <span class="label-small">IP</span><strong class="mono">
                    {!network.error && network.data?.station_connected
                        ? network.data.station_ip
                        : 'Unavailable'}
                </strong>
            </div>
        </div>
        {#if !network.error && network.data?.setup_ap_active}<p class="setup-note">
                The setup access point stays active until you select ACTIVE MODE on the device.
            </p>{/if}
        {#if network.error}<p class="notice error" role="status">{network.error}</p>{/if}
        <form bind:this={wifiForm} onsubmit={saveWifi} aria-label="Home Wi-Fi settings">
            <fieldset disabled={savingWifi}>
                <div class="form-grid">
                    <Field id="ssid" label="Network name (SSID)">
                        <input
                            id="ssid"
                            name="ssid"
                            type="text"
                            maxlength={32}
                            autocomplete="off"
                            bind:value={ssid}
                            required={!network.data?.ssid_set}
                            placeholder={network.data?.ssid_set
                                ? 'Saved; leave blank to keep'
                                : 'Enter network name'}
                            oninput={clearValidity}
                        />
                    </Field>
                    <Field id="wifi-password" label="Wi-Fi password">
                        <input
                            id="wifi-password"
                            name="password"
                            type="password"
                            minlength={8}
                            maxlength={63}
                            autocomplete="new-password"
                            bind:value={wifiPassword}
                            disabled={clearWifiPassword}
                            placeholder={network.data?.password_set
                                ? 'Saved; leave blank to keep'
                                : 'Optional (open network)'}
                            oninput={clearValidity}
                        />
                        <label class="checkbox-row" for="clear-wifi-password">
                            <input
                                id="clear-wifi-password"
                                type="checkbox"
                                bind:checked={clearWifiPassword}
                            />Clear saved password (open network)
                        </label>
                    </Field>
                </div>
                <div class="form-actions">
                    <button
                        class="button primary"
                        type="submit"
                        disabled={!network.data || !!network.error}
                    >
                        {savingWifi ? 'Saving…' : 'Save Wi-Fi settings'}
                    </button><span class="form-hint">Leave saved fields blank to keep them.</span>
                </div>
            </fieldset>
            {#if wifiMessage}<p class="notice {wifiTone}" role="status">{wifiMessage}</p>{/if}
        </form>
    </Panel>

    <Panel
        title="Home Assistant"
        description="Read your water meter and publish session summaries"
        icon="home-assistant"
    >
        <dl class="connection-strip mqtt-status">
            <div>
                <dt class="label-small">MQTT broker status</dt>
                <dd><Badge {...mqtt.broker} /></dd>
            </div>
            <div>
                <dt class="label-small">MQTT topic status</dt>
                <dd><Badge {...mqtt.topic} /></dd>
            </div>
            <div class="reading-status">
                <dt class="label-small">Meter reading</dt>
                <dd>
                    {meter.error
                        ? 'Unavailable'
                        : meter.data?.have_reading && meter.data.total_litres !== null
                          ? `${formatLitres(meter.data.total_litres)} L`
                          : 'No reading yet'}{#if !meter.error && meter.data?.have_reading}<small
                            class="subtle"
                        >
                            Updated {meter.data.reading_age_seconds} s ago
                        </small>{/if}{#if mqtt.readingError}<small class="error-text">
                            {mqtt.readingError}
                        </small>{/if}
                </dd>
            </div>
        </dl>
        {#if meter.error}<p class="notice error" role="status">{meter.error}</p>{/if}
        <form bind:this={meterForm} onsubmit={saveMeter} aria-label="Home Assistant settings">
            <fieldset disabled={!configLoaded || configLoading || savingMeter}>
                <div class="form-grid broker-address">
                    <Field
                        id="broker-host"
                        label="MQTT broker host"
                        hint="Use an IP, hostname, or .local name without mqtt://. Leave blank to use the default."
                    >
                        <input
                            id="broker-host"
                            name="host"
                            type="text"
                            maxlength={127}
                            bind:value={draft.host}
                            placeholder={device.defaults.mqtt_host}
                            aria-describedby="broker-host-hint"
                            oninput={clearValidity}
                        />
                    </Field>
                    <Field id="broker-port" label="Port">
                        <input
                            id="broker-port"
                            name="port"
                            type="number"
                            min={1}
                            max={65535}
                            step={1}
                            bind:value={draft.port}
                            placeholder={String(device.defaults.mqtt_port)}
                        />
                    </Field>
                </div>
                <div class="form-grid">
                    <Field id="broker-user" label="Broker username (optional)">
                        <input
                            id="broker-user"
                            name="username"
                            type="text"
                            maxlength={63}
                            bind:value={draft.username}
                        />
                    </Field>
                    <Field id="broker-password" label="Broker password (optional)">
                        <input
                            id="broker-password"
                            name="password"
                            type="password"
                            maxlength={63}
                            autocomplete="new-password"
                            bind:value={draft.password}
                            disabled={clearBrokerPassword}
                            placeholder={passwordSaved ? 'Saved; leave blank to keep' : 'Optional'}
                        />
                        <label class="checkbox-row" for="clear-broker-password">
                            <input
                                id="clear-broker-password"
                                type="checkbox"
                                bind:checked={clearBrokerPassword}
                            />Clear saved password
                        </label>
                    </Field>
                </div>
                <div class="form-divider"></div>
                <div class="form-grid">
                    <Field
                        id="meter-topic"
                        label="Water meter MQTT state topic"
                        hint="Use the sensor's state_topic, e.g. water_meter/total. Blank disables meter input."
                    >
                        <input
                            id="meter-topic"
                            name="topic"
                            type="text"
                            maxlength={191}
                            autocapitalize="none"
                            spellcheck="false"
                            bind:value={draft.topic}
                            aria-describedby="meter-topic-hint"
                            oninput={clearValidity}
                        />
                    </Field>
                    <Field
                        id="meter-value-key"
                        label="JSON reading field (optional)"
                        hint="Auto-detects total, current_reading, state, or value."
                    >
                        <input
                            id="meter-value-key"
                            name="value_key"
                            type="text"
                            maxlength={47}
                            autocapitalize="none"
                            spellcheck="false"
                            bind:value={draft.value_key}
                            placeholder="Auto-detect"
                            aria-describedby="meter-value-key-hint"
                            oninput={clearValidity}
                        />
                    </Field>
                </div>
                <div class="form-divider"></div>
                <Field
                    id="session-topic"
                    label="Water session data topic (optional)"
                    hint={`Publishes session summaries and discovery, e.g. ${sessionTopicSuggestion}. Use a different topic for each device. Blank disables publishing.`}
                >
                    <input
                        id="session-topic"
                        name="session_topic"
                        type="text"
                        maxlength={191}
                        autocapitalize="none"
                        spellcheck="false"
                        bind:value={draft.session_topic}
                        aria-describedby="session-topic-hint"
                        oninput={clearValidity}
                    />
                    <button
                        class="button secondary"
                        type="button"
                        onclick={() => {
                            draft.session_topic = sessionTopicSuggestion;
                            const input = meterForm.elements.namedItem(
                                'session_topic',
                            ) as HTMLInputElement;
                            input.setCustomValidity('');
                        }}
                    >
                        Use suggested topic
                    </button>
                </Field>
                <div class="form-divider"></div>
                <Field
                    id="ha-device-name"
                    label="Home Assistant device name (optional)"
                    hint="Names the device grouping your session sensors."
                >
                    <input
                        id="ha-device-name"
                        name="ha_device_name"
                        type="text"
                        maxlength={47}
                        bind:value={draft.ha_device_name}
                        placeholder={device.defaults.ha_device_name}
                        aria-describedby="ha-device-name-hint"
                        oninput={clearValidity}
                    />
                </Field>
                <div class="form-actions">
                    <button class="button primary" type="submit">
                        {configLoading
                            ? 'Loading settings…'
                            : savingMeter
                              ? 'Saving…'
                              : 'Save Home Assistant settings'}
                    </button>
                </div>
            </fieldset>
            {#if meterMessage}<p class="notice {meterTone}" role="status">{meterMessage}</p>{/if}
            {#if !configLoaded && !configLoading}<button
                    class="button secondary"
                    type="button"
                    onclick={loadMeterConfig}
                >
                    Reload settings
                </button>{/if}
        </form>
    </Panel>
</div>
