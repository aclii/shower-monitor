import { expect, test, type Page } from '@playwright/test';
import { installDevice, navigate } from './device';

async function connectivity(page: Page) {
    await navigate(page, 'Connectivity');
}

test('overview shows only four summaries and the last session', async ({ page }) => {
    await installDevice(page);
    await page.goto('/?theme=dark');
    await expect(page).toHaveTitle('Shower Monitor v1.2.3');
    await expect(page.locator('html')).toHaveAttribute('data-theme', 'dark');
    const session = page.getByRole('region', { name: 'Last water session', exact: true });
    await expect(session.getByText('01 Dec 2026 09:15', { exact: true })).toBeVisible();
    await expect(session.getByText('8 min 9 s', { exact: true })).toBeVisible();
    await expect(session.getByText('73 L', { exact: true })).toBeVisible();
    const wifi = page.getByRole('article', { name: 'Home Wi-Fi summary' });
    await expect(wifi.locator('strong')).toHaveText('Connected');
    await expect(wifi).not.toContainText('192.168.1.25');
    await expect(page.getByRole('article', { name: 'MQTT summary' }).locator('strong')).toHaveText(
        'Connected',
    );
    const battery = page.getByRole('article', { name: 'Battery summary' });
    await expect(battery.locator('strong')).toHaveText('87%');
    await expect(battery).not.toContainText('4.100');
    await expect(
        page.getByRole('article', { name: 'Room light summary' }).locator('strong'),
    ).toHaveText('On');
    await expect(page.getByRole('article')).toHaveCount(4);
    await expect(page.getByRole('heading', { level: 2 })).toHaveText(['Last water session']);
    await expect(page.getByText('MQTT broker status', { exact: true })).not.toBeVisible();
    await expect(page.getByRole('progressbar', { name: 'Battery charge' })).toHaveCount(0);
    expect(
        await page.evaluate(() => document.documentElement.scrollWidth <= window.innerWidth),
    ).toBe(true);
    await page.screenshot({
        path: `test-results/overview-${test.info().project.name}.png`,
        fullPage: true,
    });
});

test('overview fits desktop and phone screens including longer summary states', async ({
    page,
}) => {
    await installDevice(page, { haveReading: false, lightOn: null });
    await page.goto('/');
    await expect(page.getByRole('article', { name: 'Room light summary' })).toContainText(
        'Not calibrated',
    );
    await expect(
        page.getByRole('region', { name: 'Last water session', exact: true }),
    ).toContainText('73 L');
    for (const viewport of [
        { width: 1280, height: 720 },
        { width: 1024, height: 768 },
        { width: 393, height: 851 },
        { width: 360, height: 740 },
        { width: 320, height: 640 },
    ]) {
        await page.setViewportSize(viewport);
        const size = await page.evaluate(() => ({
            width: document.documentElement.scrollWidth,
            height: document.documentElement.scrollHeight,
        }));
        expect(size.width, JSON.stringify(viewport)).toBeLessThanOrEqual(viewport.width);
        expect(size.height, JSON.stringify(viewport)).toBeLessThanOrEqual(viewport.height);
    }
    await page.screenshot({
        path: `test-results/overview-small-${test.info().project.name}.png`,
        fullPage: true,
    });
});

test('sensor details keep calibration controls and connectivity drafts across navigation', async ({
    page,
}) => {
    await installDevice(page);
    await page.goto('/#sensors');
    await expect(page.getByRole('heading', { name: 'Sensors', exact: true })).toBeVisible();
    await expect(page.getByText('Voltage and state of charge', { exact: true })).toBeVisible();
    await expect(page.getByText('4.100 V', { exact: true })).toBeVisible();
    await expect(page.getByText('102.50%', { exact: true })).toBeVisible();
    await expect(page.getByRole('progressbar', { name: 'Battery charge' })).toHaveAttribute(
        'aria-valuenow',
        '87',
    );
    for (const value of ['422', '415', '434'])
        await expect(page.getByText(value, { exact: true })).toBeVisible();
    await expect(
        page.getByRole('form', { name: 'Battery calibration', exact: true }),
    ).toBeVisible();
    await expect(
        page.getByRole('form', { name: 'Room light calibration', exact: true }),
    ).toBeVisible();
    await expect(page.getByRole('link', { name: /Calibrate/ })).toHaveCount(0);
    await page.screenshot({
        path: `test-results/sensors-${test.info().project.name}.png`,
        fullPage: true,
    });
    await connectivity(page);
    await expect(page.getByText('192.168.1.25', { exact: true })).toBeVisible();
    await expect(page.getByText('MQTT broker status', { exact: true })).toBeVisible();
    await expect(page.getByText('MQTT topic status', { exact: true })).toBeVisible();
    await expect(page.locator('.reading-status')).toContainText('236,329 L');
    await expect(page.locator('.reading-status')).not.toContainText('.995');
    const input = page.getByLabel('MQTT broker host', { exact: true });
    await input.fill('unsaved-broker.local');
    await navigate(page, 'Sensors');
    await expect(page).toHaveURL(/#sensors$/);
    await page.goBack();
    await expect(page.getByRole('heading', { name: 'Connectivity', exact: true })).toBeVisible();
    await expect(input).toHaveValue('unsaved-broker.local');
    await page.goForward();
    await expect(page.getByRole('heading', { name: 'Sensors', exact: true })).toBeVisible();
});

test('last session distinguishes an absent record from zero consumption and unknown fields', async ({
    page,
}) => {
    const device = await installDevice(page, {
        lastSession: {
            have_session: false,
            completed_at: null,
            duration_seconds: null,
            litres: null,
        },
    });
    await page.goto('/');
    const session = page.getByRole('region', { name: 'Last water session', exact: true });
    await expect(session).toContainText('No water sessions recorded yet.');
    await expect(session).not.toContainText('0 L');
    device.setLastSession({
        have_session: true,
        completed_at: null,
        duration_seconds: null,
        litres: 0,
    });
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(session.getByText('Unavailable', { exact: true })).toHaveCount(2);
    await expect(session.getByText('0 L', { exact: true })).toBeVisible();
    device.setLastSession({
        have_session: true,
        completed_at: null,
        duration_seconds: 0,
        litres: 0,
    });
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(session.getByText('0 s', { exact: true })).toBeVisible();
});

test('last session explains read failures and refreshes when available again', async ({ page }) => {
    const device = await installDevice(page, { failSession: true });
    await page.goto('/');
    const session = page.getByRole('region', { name: 'Last water session', exact: true });
    await expect(session.getByRole('status')).toHaveText(
        'Could not load the last water session. Try again.',
    );
    await expect(session).not.toContainText('No water sessions recorded yet.');
    device.setSessionUnavailable(false);
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(session.getByText('73 L', { exact: true })).toBeVisible();
    await expect(session.getByRole('status')).toHaveCount(0);
});

test('header badge follows Wi-Fi status and recovers from status failures', async ({ page }) => {
    await page.setViewportSize({ width: 320, height: 800 });
    const device = await installDevice(page, { setupApActive: false });
    await page.goto('/');
    const header = page.getByRole('status', { name: 'Network status', exact: true });
    await expect(header).toHaveText('Home Wi-Fi connected');
    await expect(header.locator('.badge')).toHaveClass(/\bok\b/);
    await connectivity(page);
    await expect(header).toHaveText('Home Wi-Fi connected');
    device.setNetwork(false, false);
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(header).toHaveText('Home Wi-Fi disconnected');
    await expect(header.locator('.badge')).toHaveClass(/\bwarning\b/);
    device.setNetwork(true, false);
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(header).toHaveText('Setup access point active');
    await expect(header.locator('.badge')).toHaveClass(/\bwarning\b/);
    device.setNetworkUnavailable(true);
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(header).toHaveText('Wi-Fi status unavailable');
    await expect(header.locator('.badge')).toHaveClass(/\bmuted\b/);
    expect(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth)).toBe(
        true,
    );
    device.setNetworkUnavailable(false);
    device.setNetwork(false, true);
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(header).toHaveText('Home Wi-Fi connected');
    await expect(header.locator('.badge')).toHaveClass(/\bok\b/);
});

test('blank Wi-Fi keeps credentials and open-network clearing is explicit', async ({ page }) => {
    const device = await installDevice(page);
    await page.goto('/');
    await connectivity(page);
    const form = page.getByRole('form', { name: 'Home Wi-Fi settings', exact: true });
    await expect(form.getByLabel('Network name (SSID)')).toHaveAttribute(
        'placeholder',
        'Saved; leave blank to keep',
    );
    await form.getByRole('button', { name: 'Save Wi-Fi settings', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText('Home Wi-Fi settings saved.');
    expect(device.posts[0].fields).toEqual({ ssid: '', password: '', clear_password: '0' });
    await expect(page.getByText('192.168.1.25', { exact: true })).toBeVisible();
    await form.getByLabel('Clear saved password (open network)').check();
    await expect(form.getByLabel('Wi-Fi password', { exact: true })).toBeDisabled();
    await form.getByRole('button', { name: 'Save Wi-Fi settings', exact: true }).click();
    await expect.poll(() => device.posts.length).toBe(2);
    expect(device.posts[1].fields.clear_password).toBe('1');
});

test('first-use Wi-Fi and broker fields validate before submitting', async ({ page }) => {
    const device = await installDevice(page, { savedWifi: false });
    await page.goto('/');
    await connectivity(page);
    await page.getByRole('button', { name: 'Save Wi-Fi settings', exact: true }).click();
    expect(device.posts).toHaveLength(0);
    const form = page.getByRole('form', { name: 'Home Assistant settings', exact: true });
    await expect(
        form.getByRole('button', { name: 'Save Home Assistant settings', exact: true }),
    ).toBeEnabled();
    await form.getByLabel('MQTT broker host', { exact: true }).fill('mqtt://wrong');
    await form.getByRole('button', { name: 'Save Home Assistant settings', exact: true }).click();
    expect(device.posts).toHaveLength(0);
    await form.getByLabel('MQTT broker host', { exact: true }).fill('');
    await form.getByLabel('Port', { exact: true }).fill('');
    await form.getByRole('button', { name: 'Save Home Assistant settings', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText('Home Assistant settings saved.');
    expect(device.posts[0].fields.host).toBe('');
    expect(device.posts[0].fields.port).toBe('');
    await expect(form.getByLabel('MQTT broker host', { exact: true })).toHaveValue(
        'homeassistant.local',
    );
});

test('MQTT errors stay beside the matching status and polling preserves drafts', async ({
    page,
}) => {
    const device = await installDevice(page, { brokerError: 'authentication_failed' });
    await page.goto('/');
    await connectivity(page);
    const broker = page
        .locator('.mqtt-status > div')
        .filter({ has: page.getByText('MQTT broker status', { exact: true }) });
    await expect(broker).toContainText('Authentication failed');
    const input = page.getByLabel('MQTT broker host', { exact: true });
    await input.fill('my-unsaved-broker.local');
    device.setError('subscribe_failed');
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(page.locator('.mqtt-status')).toContainText('Subscription failed');
    await expect(input).toHaveValue('my-unsaved-broker.local');
    device.setError('invalid_payload');
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(page.locator('.reading-status')).toContainText('Invalid MQTT payload');
    await expect(page.locator('.reading-status')).toContainText('236,329 L');
    await page.screenshot({
        path: `test-results/connectivity-${test.info().project.name}.png`,
        fullPage: true,
    });
});

test('MQTT summary catches broker, subscription, and reading faults', async ({ page }) => {
    const device = await installDevice(page);
    await page.goto('/');
    const summary = page.getByRole('article', { name: 'MQTT summary' }).locator('strong');
    await expect(summary).toHaveText('Connected');
    for (const error of ['authentication_failed', 'subscribe_failed', 'invalid_payload']) {
        device.setError(error);
        await page.getByRole('button', { name: 'Refresh', exact: true }).click();
        await expect(page.getByRole('button', { name: 'Refresh', exact: true })).toBeEnabled();
        await expect(summary).toHaveText('Error');
        await expect(summary).toHaveClass(/error-text/);
    }
    device.setError('');
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(summary).toHaveText('Connected');
    await expect(summary).not.toHaveClass(/error-text/);
});

test('MQTT summary waits for the first valid reading', async ({ page }) => {
    await installDevice(page, { haveReading: false });
    await page.goto('/');
    await expect(page.getByRole('article', { name: 'MQTT summary' }).locator('strong')).toHaveText(
        'No reading yet',
    );
});

test('light summary shows calibrated state while preserving raw details', async ({ page }) => {
    const device = await installDevice(page, { lightOn: false });
    await page.goto('/');
    const summary = page.getByRole('article', { name: 'Room light summary' });
    await expect(summary.locator('strong')).toHaveText('Off');
    await expect(summary).not.toContainText('422');
    for (const [value, label] of [
        [null, 'Not calibrated'],
        [true, 'On'],
        [false, 'Off'],
    ] as const) {
        device.setLightOn(value);
        await page.getByRole('button', { name: 'Refresh', exact: true }).click();
        await expect(summary.locator('strong')).toHaveText(label);
    }
    await navigate(page, 'Sensors');
    await expect(page.getByText('422', { exact: true })).toBeVisible();
});

test('failed settings load cannot overwrite saved configuration', async ({ page }) => {
    const device = await installDevice(page, { failConfig: true });
    await page.goto('/');
    await connectivity(page);
    await expect(
        page.getByRole('button', { name: 'Save Home Assistant settings', exact: true }),
    ).toBeDisabled();
    await expect(page.getByRole('button', { name: 'Reload settings' })).toBeVisible();
    expect(device.posts).toHaveLength(0);
});

test('calibration, session and device controls remain linked from navigation', async ({ page }) => {
    await installDevice(page);
    await page.goto('/');
    if (await page.getByRole('button', { name: 'Open navigation' }).isVisible())
        await page.getByRole('button', { name: 'Open navigation' }).click();
    const navigation = page.getByRole('navigation', { name: 'Main navigation' });
    await expect(navigation.getByRole('link', { name: 'Sensors' })).toHaveAttribute(
        'href',
        '#sensors',
    );
    await expect(
        navigation.getByRole('link', { name: 'Water session', exact: true }),
    ).toHaveAttribute('href', '#water-session');
    await expect(navigation.getByRole('link', { name: 'Device' })).toHaveAttribute(
        'href',
        '#device',
    );
});

test('small phones fit overview and long connection errors', async ({ page }) => {
    await page.setViewportSize({ width: 320, height: 800 });
    await installDevice(page, { brokerError: 'authentication_failed' });
    await page.goto('/');
    await expect(page.getByRole('heading', { name: 'Overview', exact: true })).toBeVisible();
    expect(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth)).toBe(
        true,
    );
    await connectivity(page);
    await expect(page.locator('.mqtt-status')).toContainText('Authentication failed');
    expect(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth)).toBe(
        true,
    );
});
