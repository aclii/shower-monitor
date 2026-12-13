import { expect, test } from '@playwright/test';
import { installDevice, navigate } from './device';

const image = {
    name: 'firmware.bin',
    mimeType: 'application/octet-stream',
    buffer: Buffer.from([0xe9, 0, 1, 2, 0xff, 0x26, 0x3d, 0x2b]),
};

test('Device opens natively with firmware-provided time zones and the saved theme', async ({
    page,
}) => {
    await installDevice(page, {
        timezone: {
            zone: 10,
            zones: [
                { id: 0, name: 'UTC' },
                { id: 10, name: 'India (IST)' },
            ],
        },
    });
    await page.goto('/#device');
    await expect(page.getByRole('heading', { name: 'Device', exact: true })).toBeVisible();
    const time = page.getByRole('form', { name: 'Time zone', exact: true });
    await expect(time.getByLabel('Local time zone', { exact: true })).toHaveValue('10');
    await expect(time.getByRole('option')).toHaveCount(2);
    await expect(page.getByLabel('Theme', { exact: true })).toHaveValue('light');
    await expect(page.getByText('Currently running v1.2.3.', { exact: false })).toBeVisible();
    await expect(page.getByRole('link', { name: 'All settings' })).toHaveCount(0);
    await page.screenshot({
        path: `test-results/device-${test.info().project.name}.png`,
        fullPage: true,
    });
    await page.goto('/?theme=dark#device');
    await expect(page.getByLabel('Theme', { exact: true })).toHaveValue('dark');
    await page.screenshot({
        path: `test-results/device-dark-${test.info().project.name}.png`,
        fullPage: true,
    });
    await page.setViewportSize({ width: 320, height: 800 });
    expect(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth)).toBe(
        true,
    );
});

test('time zone saves, preserves a rejected draft, and refreshes session times', async ({
    page,
}) => {
    const device = await installDevice(page);
    await page.goto('/#device');
    const form = page.getByRole('form', { name: 'Time zone', exact: true });
    await expect(form.getByLabel('Local time zone', { exact: true })).toHaveValue('1');
    await form.getByLabel('Local time zone', { exact: true }).selectOption('11');
    device.setPostFailure('/api/timezone', 'Could not save the time zone. Try again.');
    await form.getByRole('button', { name: 'Save time zone', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText('Could not save the time zone. Try again.');
    await expect(form.getByLabel('Local time zone', { exact: true })).toHaveValue('11');
    device.setPostFailure('/api/timezone', null);
    device.setLastSession({
        have_session: true,
        completed_at: '01 Dec 2026  18:15',
        duration_seconds: 489,
        litres: 73,
    });
    await form.getByRole('button', { name: 'Save time zone', exact: true }).click();
    await expect(form.getByRole('status')).toContainText('Time zone saved.');
    expect(device.posts.at(-1)).toEqual({ path: '/api/timezone', fields: { zone: '11' } });
    await navigate(page, 'Overview');
    await expect(page.getByText('01 Dec 2026 18:15')).toBeVisible();
    await page.reload();
    await navigate(page, 'Device');
    await expect(form.getByLabel('Local time zone', { exact: true })).toHaveValue('11');
});

test('theme changes only after saving successfully and persists through navigation', async ({
    page,
}) => {
    const device = await installDevice(page);
    await page.goto('/#device');
    const form = page.getByRole('form', { name: 'UI theme', exact: true });
    await expect(form.getByLabel('Theme', { exact: true })).toHaveValue('light');
    await form.getByLabel('Theme', { exact: true }).selectOption('dark');
    await expect(page.locator('html')).toHaveAttribute('data-theme', 'light');
    device.setPostFailure('/api/ui/theme', 'Could not save the UI theme. Try again.');
    await form.getByRole('button', { name: 'Save theme', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText('Could not save the UI theme. Try again.');
    await expect(page.locator('html')).toHaveAttribute('data-theme', 'light');
    device.setPostFailure('/api/ui/theme', null);
    await form.getByRole('button', { name: 'Save theme', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText(
        'Theme saved. The device display is updating.',
    );
    await expect(page.locator('html')).toHaveAttribute('data-theme', 'dark');
    expect(device.posts.at(-1)).toEqual({ path: '/api/ui/theme', fields: { theme: 'dark' } });
    await navigate(page, 'Overview');
    await expect(page.locator('html')).toHaveAttribute('data-theme', 'dark');
    await navigate(page, 'Device');
    await expect(form.getByLabel('Theme', { exact: true })).toHaveValue('dark');
    await form.getByLabel('Theme', { exact: true }).selectOption('light');
    await form.getByRole('button', { name: 'Save theme', exact: true }).click();
    await expect(page.locator('html')).toHaveAttribute('data-theme', 'light');
});

for (const config of [
    {
        path: '/api/timezone',
        form: 'Time zone',
        save: 'Save time zone',
        retry: 'Reload time zone',
        label: 'Local time zone',
        value: '1',
    },
    {
        path: '/api/ui/theme',
        form: 'UI theme',
        save: 'Save theme',
        retry: 'Reload theme',
        label: 'Theme',
        value: 'light',
    },
]) {
    test(`${config.form} cannot overwrite settings after a load failure`, async ({ page }) => {
        const device = await installDevice(page, {
            readFailures: { [config.path]: 'Settings temporarily unavailable.' },
        });
        await page.goto('/#device');
        const form = page.getByRole('form', { name: config.form, exact: true });
        await expect(form.getByRole('status')).toHaveText('Settings temporarily unavailable.');
        await expect(form.getByRole('button', { name: config.save, exact: true })).toBeDisabled();
        await expect(form.getByLabel(config.label, { exact: true })).toBeDisabled();
        device.setReadFailure(config.path, null);
        await form.getByRole('button', { name: config.retry, exact: true }).click();
        await expect(form.getByLabel(config.label, { exact: true })).toHaveValue(config.value);
        await expect(form.getByRole('button', { name: config.save, exact: true })).toBeEnabled();
        expect(device.posts).toHaveLength(0);
    });
}

test('Device drafts and selected firmware survive polling and navigation', async ({ page }) => {
    const device = await installDevice(page);
    await page.clock.install();
    await page.goto('/');
    await expect(page.getByRole('heading', { name: 'Overview', exact: true })).toBeVisible();
    expect(device.gets).not.toContain('/api/timezone');
    await navigate(page, 'Device');
    const zone = page.getByLabel('Local time zone', { exact: true });
    const theme = page.getByLabel('Theme', { exact: true });
    await expect(zone).toHaveValue('1');
    await expect(theme).toHaveValue('light');
    await zone.selectOption('0');
    await theme.selectOption('dark');
    await page.getByLabel('Firmware file', { exact: true }).setInputFiles(image);
    const reads = device.gets.filter(
        (path) => path === '/api/timezone' || path === '/api/ui/theme',
    ).length;
    await page.clock.runFor(6000);
    await navigate(page, 'Overview');
    await navigate(page, 'Device');
    await expect(zone).toHaveValue('0');
    await expect(theme).toHaveValue('dark');
    expect(
        await page
            .getByLabel('Firmware file', { exact: true })
            .evaluate((input: HTMLInputElement) => input.files?.[0].name),
    ).toBe('firmware.bin');
    expect(
        device.gets.filter((path) => path === '/api/timezone' || path === '/api/ui/theme'),
    ).toHaveLength(reads);
    expect(device.posts).toHaveLength(0);
});

test('firmware file picker opens from a click or mobile tap', async ({ page, isMobile }) => {
    const device = await installDevice(page);
    await page.goto('/#device');
    const input = page.getByLabel('Firmware file', { exact: true });
    await expect(input).toBeEnabled();
    const picking = page.waitForEvent('filechooser');
    if (isMobile) await input.tap();
    else await input.click();
    const picker = await picking;
    expect(picker.isMultiple()).toBe(false);
    await picker.setFiles(image);
    expect(await input.evaluate((element: HTMLInputElement) => element.files?.[0].name)).toBe(
        'firmware.bin',
    );
    expect(device.uploads).toHaveLength(0);
});

test('firmware selection rejects missing, empty, non-binary and initial images, and respects cancellation', async ({
    page,
}) => {
    const device = await installDevice(page);
    await page.goto('/#device');
    const form = page.getByRole('form', { name: 'Firmware update', exact: true });
    const submit = form.getByRole('button', { name: 'Install firmware', exact: true });
    await submit.click();
    await expect(form.getByRole('status')).toHaveText(
        'Choose an application .bin file for your board.',
    );
    for (const [file, message] of [
        [{ ...image, name: 'source.zip' }, 'Choose a .bin firmware file.'],
        [
            { ...image, name: 'firmware-initial.bin' },
            'Use an application image for portal updates. Initial images are for USB installation.',
        ],
        [
            { ...image, name: 'firmware-initial-switched-i2c.bin' },
            'Use an application image for portal updates. Initial images are for USB installation.',
        ],
        [
            { ...image, buffer: Buffer.alloc(0) },
            'The firmware file is empty. Choose an application image from a release.',
        ],
    ] as const) {
        await form.getByLabel('Firmware file', { exact: true }).setInputFiles(file);
        await submit.click();
        await expect(form.getByRole('status')).toHaveText(message);
    }
    await form.getByLabel('Firmware file', { exact: true }).setInputFiles({
        ...image,
        name: 'firmware-switched-i2c.bin',
    });
    page.once('dialog', (dialog) => dialog.dismiss());
    await submit.click();
    await expect(submit).toBeEnabled();
    expect(device.uploads).toHaveLength(0);
});

test('firmware sends raw bytes once, pauses polling, and waits for the installation acknowledgement', async ({
    page,
}) => {
    const device = await installDevice(page);
    await page.clock.install();
    let release!: () => void;
    const pending = new Promise<void>((resolve) => (release = resolve));
    let uploaded: Buffer | null = null;
    await page.route('**/api/firmware', async (route) => {
        expect(route.request().headers()['content-type']).toBe('application/octet-stream');
        uploaded = route.request().postDataBuffer();
        await pending;
        await route.fulfill({ json: { message: 'Firmware installed. Restarting…' } });
    });
    await page.goto('/#connectivity');
    await expect(
        page.getByRole('button', { name: 'Save Wi-Fi settings', exact: true }),
    ).toBeEnabled();
    await navigate(page, 'Device');
    const form = page.getByRole('form', { name: 'Firmware update', exact: true });
    await form.getByLabel('Firmware file', { exact: true }).setInputFiles({
        ...image,
        name: 'firmware-switched-i2c.bin',
    });
    page.once('dialog', (dialog) => dialog.accept());
    await form.getByRole('button', { name: 'Install firmware', exact: true }).click();
    await expect.poll(() => uploaded).toEqual(image.buffer);
    await expect(form.getByRole('button', { name: 'Installing…', exact: true })).toBeDisabled();
    await expect(form.getByLabel('Firmware file', { exact: true })).toBeDisabled();
    await expect(page.getByRole('button', { name: 'Save theme', exact: true })).toBeDisabled();
    await expect(page.getByRole('button', { name: 'Save time zone', exact: true })).toBeDisabled();
    await expect(page.getByRole('button', { name: 'Save location', exact: true })).toBeDisabled();
    await expect(form.getByText('Firmware installed.', { exact: false })).toHaveCount(0);
    await expect(page.getByRole('button', { name: 'Refresh', exact: true })).toBeDisabled();
    const reads = device.gets.length;
    await page.clock.runFor(15_000);
    expect(device.gets).toHaveLength(reads);
    await navigate(page, 'Connectivity');
    await expect(
        page.getByRole('button', { name: 'Save Wi-Fi settings', exact: true }),
    ).toBeDisabled();
    await expect(page.getByText('Firmware update in progress.', { exact: false })).toBeVisible();
    await navigate(page, 'Device');
    release();
    await expect(
        form.getByText(
            'Firmware installed. The device is restarting. Reload the portal once it is ready.',
        ),
    ).toBeVisible();
    await expect(form.getByRole('button', { name: 'Installed', exact: true })).toBeDisabled();
    await expect(form.getByRole('button', { name: 'Reload portal', exact: true })).toBeVisible();
    await expect(page.getByRole('progressbar', { name: 'Firmware upload' })).toHaveAttribute(
        'value',
        '100',
    );
    await page.clock.runFor(15_000);
    expect(device.gets).toHaveLength(reads);
});

test('rejected firmware displays the device explanation and permits a deliberate retry', async ({
    page,
}) => {
    const device = await installDevice(page);
    device.setPostFailure(
        '/api/firmware',
        'The file is not a valid firmware image. Choose firmware.bin from a Shower Monitor release.',
    );
    await page.goto('/#device');
    const form = page.getByRole('form', { name: 'Firmware update', exact: true });
    await form.getByLabel('Firmware file', { exact: true }).setInputFiles(image);
    page.on('dialog', (dialog) => dialog.accept());
    await form.getByRole('button', { name: 'Install firmware', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText(
        'The file is not a valid firmware image. Choose firmware.bin from a Shower Monitor release.',
    );
    expect(device.uploads).toEqual([image.buffer]);
    await expect(form.getByRole('button', { name: 'Install firmware', exact: true })).toBeEnabled();
    await expect(page.getByRole('button', { name: 'Save theme', exact: true })).toBeEnabled();
    device.setPostFailure('/api/firmware', null);
    await form.getByRole('button', { name: 'Install firmware', exact: true }).click();
    await expect(form.getByRole('button', { name: 'Reload portal', exact: true })).toBeVisible();
    expect(device.uploads).toEqual([image.buffer, image.buffer]);
});

test('a dropped upload connection does not claim installation or retry automatically', async ({
    page,
}) => {
    await installDevice(page);
    let attempts = 0;
    await page.route('**/api/firmware', async (route) => {
        attempts++;
        await route.abort('connectionfailed');
    });
    await page.goto('/#device');
    const form = page.getByRole('form', { name: 'Firmware update', exact: true });
    await form.getByLabel('Firmware file', { exact: true }).setInputFiles(image);
    page.once('dialog', (dialog) => dialog.accept());
    await form.getByRole('button', { name: 'Install firmware', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText(
        'Upload connection failed. Check the device and its firmware version before trying again.',
    );
    await expect(form.getByRole('button', { name: 'Install firmware', exact: true })).toBeEnabled();
    await expect(form.getByRole('button', { name: 'Reload portal', exact: true })).toHaveCount(0);
    expect(attempts).toBe(1);
});
