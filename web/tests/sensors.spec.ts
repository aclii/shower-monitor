import { expect, test } from '@playwright/test';
import { installDevice, navigate } from './device';

test('battery calibration validates input and reports the saved correction', async ({ page }) => {
    const device = await installDevice(page);
    await page.goto('/#sensors');
    const form = page.getByRole('form', { name: 'Battery calibration', exact: true });
    const input = form.getByLabel('Multimeter reading (mV)', { exact: true });
    const calibrate = form.getByRole('button', { name: 'Calibrate battery', exact: true });
    for (const value of ['', '2499', '5001', '4100.5']) {
        await input.fill(value);
        await calibrate.click();
        expect(device.posts).toHaveLength(0);
        expect(await input.evaluate((node: HTMLInputElement) => node.checkValidity())).toBe(false);
    }
    await input.fill('4200');
    await calibrate.click();
    const status = form.getByRole('status');
    await expect(status).toContainText('Correction saved');
    await expect(status.getByRole('listitem')).toHaveText([
        'Current ADC: 4.000 V',
        'Corrected ADC: 4.200 V',
        'Correction: 105.00%',
    ]);
    expect(device.posts).toEqual([
        { path: '/api/battery/calibrate', fields: { meter_mv: '4200' } },
    ]);
    await expect(page.getByText('4.200 V', { exact: true })).toBeVisible();
    // Reset must work even when the multimeter field is empty.
    await input.fill('');
    await form.getByRole('button', { name: 'Reset calibration', exact: true }).click();
    await expect(status).toHaveText('Default calibration restored.');
    await expect(status.getByRole('list')).toHaveCount(0);
    expect(device.posts[1]).toEqual({ path: '/api/battery/reset', fields: {} });
    await expect(page.getByText('4.000 V', { exact: true })).toBeVisible();
    await expect(page.getByText('100.00%', { exact: true })).toBeVisible();
});

test('battery save and reset failures preserve input and allow retry', async ({ page }) => {
    const device = await installDevice(page);
    await page.goto('/#sensors');
    const form = page.getByRole('form', { name: 'Battery calibration', exact: true });
    const input = form.getByLabel('Multimeter reading (mV)', { exact: true });
    const error = 'Could not save the battery correction. Try again.';
    await expect(page.getByText('4.100 V', { exact: true })).toBeVisible();
    device.setPostFailure('/api/battery/calibrate', error);
    await input.fill('4200');
    await form.getByRole('button', { name: 'Calibrate battery', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText(error);
    await expect(input).toHaveValue('4200');
    await expect(page.getByText('4.100 V', { exact: true })).toBeVisible();
    device.setPostFailure('/api/battery/calibrate', null);
    await form.getByRole('button', { name: 'Calibrate battery', exact: true }).click();
    await expect(form.getByRole('status')).toContainText('Correction saved');
    device.setPostFailure('/api/battery/reset', error);
    await form.getByRole('button', { name: 'Reset calibration', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText(error);
    await expect(form.getByRole('status')).not.toContainText('Current ADC:');
    device.setPostFailure('/api/battery/reset', null);
    await form.getByRole('button', { name: 'Reset calibration', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText('Default calibration restored.');
});

test('battery sampling survives navigation and prevents duplicate actions', async ({ page }) => {
    const device = await installDevice(page);
    let release!: () => void;
    const gate = new Promise<void>((resolve) => {
        release = resolve;
    });
    await page.route('**/api/battery/calibrate', async (route) => {
        await gate;
        await route.fallback();
    });
    await page.goto('/#sensors');
    const form = page.getByRole('form', { name: 'Battery calibration', exact: true });
    await form.getByLabel('Multimeter reading (mV)', { exact: true }).fill('4200');
    await form.getByRole('button', { name: 'Calibrate battery', exact: true }).click();
    await expect(form.getByRole('button', { name: 'Sampling…', exact: true })).toBeDisabled();
    await expect(
        form.getByRole('button', { name: 'Reset calibration', exact: true }),
    ).toBeDisabled();
    await navigate(page, 'Overview');
    release();
    await expect.poll(() => device.posts.length).toBe(1);
    await navigate(page, 'Sensors');
    await expect(form.getByRole('status')).toContainText('Correction saved');
    await expect(form.getByLabel('Multimeter reading (mV)', { exact: true })).toHaveValue('4200');
});

test('first-use light calibration captures zero and loads device timing values', async ({
    page,
}) => {
    const device = await installDevice(page, {
        lightOn: null,
        lightConfig: {
            configured: false,
            light_off_threshold_raw: 0,
            light_on_threshold_raw: 0,
            hysteresis_percent: 19,
            wake_interval_seconds: 37,
        },
    });
    await page.goto('/?theme=dark#sensors');
    const form = page.getByRole('form', { name: 'Room light calibration', exact: true });
    await expect(form.getByLabel('Light-off threshold', { exact: true })).toBeEmpty();
    await expect(form.getByLabel('Light-on threshold', { exact: true })).toBeEmpty();
    await expect(form.getByLabel('Threshold hysteresis (%)', { exact: true })).toHaveValue('19');
    await expect(
        form.getByLabel('Light sampling and wake interval (seconds)', { exact: true }),
    ).toHaveValue('37');
    await expect(form.getByRole('status')).toContainText('Light thresholds are not configured.');
    const current = page
        .locator('.status-list > div')
        .filter({ has: page.getByText('Current', { exact: true }) })
        .locator('dd');
    device.setLightAverage(0);
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(current).toHaveText('0');
    await form
        .getByRole('button', { name: 'Use current reading for light off', exact: true })
        .click();
    await expect(form.getByLabel('Light-off threshold', { exact: true })).toHaveValue('0');
    device.setLightAverage(900);
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(current).toHaveText('900');
    await form
        .getByRole('button', { name: 'Use current reading for light on', exact: true })
        .click();
    await expect(form.getByLabel('Light-on threshold', { exact: true })).toHaveValue('900');
    await form.getByRole('button', { name: 'Save light settings', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText(
        'Light settings saved. Changes apply the next time standby starts.',
    );
    expect(device.posts).toEqual([
        {
            path: '/api/light/config',
            fields: {
                off_raw: '0',
                on_raw: '900',
                hysteresis_percent: '19',
                wake_interval_seconds: '37',
            },
        },
    ]);
    await page.screenshot({
        path: `test-results/sensors-dark-${test.info().project.name}.png`,
        fullPage: true,
    });
});

test('light calibration validates ranges, distinct thresholds and either polarity', async ({
    page,
}) => {
    const device = await installDevice(page, {
        lightConfig: {
            configured: true,
            light_off_threshold_raw: 3000,
            light_on_threshold_raw: 300,
            hysteresis_percent: 15,
            wake_interval_seconds: 30,
        },
    });
    await page.goto('/#sensors');
    const form = page.getByRole('form', { name: 'Room light calibration', exact: true });
    const save = form.getByRole('button', { name: 'Save light settings', exact: true });
    const off = form.getByLabel('Light-off threshold', { exact: true });
    const on = form.getByLabel('Light-on threshold', { exact: true });
    const hysteresis = form.getByLabel('Threshold hysteresis (%)', { exact: true });
    const interval = form.getByLabel('Light sampling and wake interval (seconds)', { exact: true });
    await expect(off).toHaveValue('3000');
    await expect(on).toHaveValue('300');
    for (const [input, invalidValues, original] of [
        [off, ['', '-1', '4096', '100.5'], '3000'],
        [on, ['', '-1', '4096', '100.5'], '300'],
        [hysteresis, ['', '4', '51', '15.5'], '15'],
        [interval, ['', '9', '3601', '30.5'], '30'],
    ] as const) {
        for (const value of invalidValues) {
            await input.fill(value);
            await save.click();
            expect(device.posts).toHaveLength(0);
            expect(await input.evaluate((node: HTMLInputElement) => node.checkValidity())).toBe(
                false,
            );
        }
        await input.fill(original);
    }
    await on.fill('3000');
    await save.click();
    expect(device.posts).toHaveLength(0);
    expect(await on.evaluate((node: HTMLInputElement) => node.validationMessage)).toBe(
        'Light-off and light-on thresholds must differ.',
    );
    // Changing either endpoint must clear the cross-field validation error.
    await off.fill('0');
    await on.fill('4095');
    await hysteresis.fill('50');
    await interval.fill('3600');
    await save.click();
    await expect(form.getByRole('status')).toContainText('Light settings saved.');
    expect(device.posts[0].fields).toEqual({
        off_raw: '0',
        on_raw: '4095',
        hysteresis_percent: '50',
        wake_interval_seconds: '3600',
    });
    await off.fill('4095');
    await on.fill('0');
    await hysteresis.fill('5');
    await interval.fill('10');
    await save.click();
    await expect.poll(() => device.posts.length).toBe(2);
    expect(device.posts[1].fields).toEqual({
        off_raw: '4095',
        on_raw: '0',
        hysteresis_percent: '5',
        wake_interval_seconds: '10',
    });
});

test('light settings load failure blocks edits and saving until retry succeeds', async ({
    page,
}) => {
    const device = await installDevice(page, { failLightConfig: true });
    await page.goto('/#sensors');
    const form = page.getByRole('form', { name: 'Room light calibration', exact: true });
    await expect(form.getByRole('status')).toHaveText(
        'Could not load light settings. Reload the page.',
    );
    await expect(form.getByLabel('Light-off threshold', { exact: true })).toBeDisabled();
    await expect(
        form.getByRole('button', { name: 'Save light settings', exact: true }),
    ).toBeDisabled();
    await expect(
        form.getByRole('button', { name: 'Use current reading for light off', exact: true }),
    ).toBeDisabled();
    expect(device.posts).toHaveLength(0);
    await expect(
        page.getByRole('button', { name: 'Calibrate battery', exact: true }),
    ).toBeEnabled();
    device.setLightConfigUnavailable(false);
    await form.getByRole('button', { name: 'Reload light settings', exact: true }).click();
    await expect(form.getByLabel('Light-off threshold', { exact: true })).toHaveValue('100');
    await expect(
        form.getByRole('button', { name: 'Save light settings', exact: true }),
    ).toBeEnabled();
    await expect(
        form.getByRole('button', { name: 'Reload light settings', exact: true }),
    ).toHaveCount(0);
});

test('sensor drafts survive refresh and navigation while failed readings block capture', async ({
    page,
}) => {
    await page.setViewportSize({ width: 320, height: 800 });
    const device = await installDevice(page);
    await page.goto('/#sensors');
    const form = page.getByRole('form', { name: 'Room light calibration', exact: true });
    const off = form.getByLabel('Light-off threshold', { exact: true });
    const meter = page.getByLabel('Multimeter reading (mV)', { exact: true });
    await expect(off).toHaveValue('100');
    await off.fill('1234');
    await meter.fill('4200');
    device.setLightUnavailable(true);
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(
        page.getByText('Could not read the light sensor. Check its connection and try again.', {
            exact: true,
        }),
    ).toBeVisible();
    await expect(
        form.getByRole('button', { name: 'Use current reading for light off', exact: true }),
    ).toBeDisabled();
    await navigate(page, 'Overview');
    await navigate(page, 'Sensors');
    await expect(off).toHaveValue('1234');
    await expect(meter).toHaveValue('4200');
    device.setLightUnavailable(false);
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await expect(
        form.getByRole('button', { name: 'Use current reading for light off', exact: true }),
    ).toBeEnabled();
    await expect(off).toHaveValue('1234');
    expect(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth)).toBe(
        true,
    );
});

test('light save errors retain drafts and pending saves survive navigation', async ({ page }) => {
    const device = await installDevice(page);
    await page.goto('/#sensors');
    const form = page.getByRole('form', { name: 'Room light calibration', exact: true });
    const off = form.getByLabel('Light-off threshold', { exact: true });
    await expect(off).toHaveValue('100');
    await off.fill('1234');
    device.setPostFailure('/api/light/config', 'Could not save light settings. Try again.');
    await form.getByRole('button', { name: 'Save light settings', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText('Could not save light settings. Try again.');
    await expect(off).toHaveValue('1234');
    device.setPostFailure('/api/light/config', null);
    let release!: () => void;
    const gate = new Promise<void>((resolve) => {
        release = resolve;
    });
    await page.route('**/api/light/config', async (route) => {
        if (route.request().method() === 'POST') await gate;
        await route.fallback();
    });
    await form.getByRole('button', { name: 'Save light settings', exact: true }).click();
    await expect(form.getByRole('button', { name: 'Saving…', exact: true })).toBeDisabled();
    await expect(
        form.getByRole('button', { name: 'Use current reading for light on', exact: true }),
    ).toBeDisabled();
    await navigate(page, 'Connectivity');
    release();
    await expect.poll(() => device.posts.length).toBe(2);
    await navigate(page, 'Sensors');
    await expect(form.getByRole('status')).toContainText('Light settings saved.');
    await expect(off).toHaveValue('1234');
});
