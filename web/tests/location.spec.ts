import { expect, test } from '@playwright/test';
import { installDevice, navigate } from './device';

test('a saved location identifies the portal and supplies the Home Assistant default', async ({
    page,
}) => {
    await installDevice(page, { location: 'Ground floor' });
    await page.goto('/?location=Ground%20floor');
    await expect(page.locator('.breadcrumb .device-name')).toHaveText(
        'Shower Monitor [Ground floor]',
    );
    await expect(page).toHaveTitle('Shower Monitor [Ground floor] v1.2.3');
    await navigate(page, 'Device');
    await expect(page.getByLabel('Location (optional)', { exact: true })).toHaveValue(
        'Ground floor',
    );
    await page.screenshot({
        path: `test-results/location-${test.info().project.name}.png`,
        fullPage: true,
    });
    await navigate(page, 'Connectivity');
    const name = page.getByLabel('Home Assistant device name (optional)', { exact: true });
    await expect(name).toBeEmpty();
    await expect(name).toHaveAttribute('placeholder', 'Shower Monitor - Ground floor');
    await expect(page.locator('#session-topic-hint')).toContainText(
        'shower_monitor_ground_floor/session',
    );
    await expect(
        page.getByLabel('Water session data topic (optional)', { exact: true }),
    ).toBeEmpty();
});

test('saving a location updates the header and inherited name without replacing connectivity drafts', async ({
    page,
}) => {
    const device = await installDevice(page, { sessionTopic: 'custom/session' });
    await page.goto('/#connectivity');
    await expect(page.getByLabel('MQTT broker host', { exact: true })).toHaveValue(
        'homeassistant.local',
    );
    await page.getByLabel('MQTT broker host', { exact: true }).fill('mqtt.home');
    await navigate(page, 'Device');
    const form = page.getByRole('form', { name: 'Device location', exact: true });
    await form.getByLabel('Location (optional)', { exact: true }).fill('  Ground floor  ');
    await form.getByRole('button', { name: 'Save location', exact: true }).click();
    await expect(form.getByRole('status')).toContainText('Location saved.');
    await expect(form.getByRole('status')).toContainText('Reconnect Wi-Fi or restart');
    await expect(form.getByLabel('Location (optional)', { exact: true })).toHaveValue(
        'Ground floor',
    );
    expect(device.posts).toEqual([
        { path: '/api/device/location', fields: { location: 'Ground floor' } },
    ]);
    await expect(page.locator('.breadcrumb .device-name')).toHaveText(
        'Shower Monitor [Ground floor]',
    );
    await expect(page).toHaveTitle('Shower Monitor [Ground floor] v1.2.3');
    await navigate(page, 'Connectivity');
    await expect(page.getByLabel('MQTT broker host', { exact: true })).toHaveValue('mqtt.home');
    await expect(
        page.getByLabel('Home Assistant device name (optional)', { exact: true }),
    ).toHaveAttribute('placeholder', 'Shower Monitor - Ground floor');
    await expect(page.locator('#session-topic-hint')).toContainText(
        'shower_monitor_ground_floor/session',
    );
    await expect(
        page.getByLabel('Water session data topic (optional)', { exact: true }),
    ).toHaveValue('custom/session');
    await navigate(page, 'Overview');
    await expect(page.locator('.breadcrumb .device-name')).toHaveText(
        'Shower Monitor [Ground floor]',
    );
});

for (const [location, topic] of [
    ['Ground floor', 'shower_monitor_ground_floor/session'],
    ['Upstairs', 'shower_monitor_upstairs/session'],
]) {
    test(`${location} can replace a shared session topic with its own suggestion`, async ({
        page,
    }) => {
        const device = await installDevice(page, {
            location,
            sessionTopic: 'shower_monitor/session',
        });
        await page.goto(`/?location=${encodeURIComponent(location)}#connectivity`);
        const input = page.getByLabel('Water session data topic (optional)', { exact: true });
        await expect(input).toHaveValue('shower_monitor/session');
        await expect(page.locator('#session-topic-hint')).toContainText(topic);
        await page.getByRole('button', { name: 'Use suggested topic', exact: true }).click();
        await expect(input).toHaveValue(topic);
        expect(device.posts).toHaveLength(0);
        const save = page.getByRole('button', {
            name: 'Save Home Assistant settings',
            exact: true,
        });
        await save.click();
        await expect(
            page.getByText('Home Assistant settings saved.', { exact: true }),
        ).toBeVisible();
        expect(device.posts.at(-1)?.fields.session_topic).toBe(topic);
        await expect(input).toHaveValue(topic);
        await input.fill('');
        await save.click();
        await expect(input).toBeEmpty();
        await expect.poll(() => device.posts.at(-1)?.fields.session_topic).toBe('');
    });
}

test('an explicit Home Assistant name is preserved and clearing it restores the location-based default', async ({
    page,
}) => {
    const device = await installDevice(page, { haDeviceName: 'Custom bathroom' });
    await page.goto('/#connectivity');
    const name = page.getByLabel('Home Assistant device name (optional)', { exact: true });
    await expect(name).toHaveValue('Custom bathroom');
    await navigate(page, 'Device');
    await page.getByLabel('Location (optional)', { exact: true }).fill('Ground floor');
    await page.getByRole('button', { name: 'Save location', exact: true }).click();
    await expect(
        page.getByRole('form', { name: 'Device location', exact: true }).getByRole('status'),
    ).toContainText('Location saved.');
    await navigate(page, 'Connectivity');
    await expect(name).toHaveValue('Custom bathroom');
    await expect(name).toHaveAttribute('placeholder', 'Shower Monitor - Ground floor');
    await name.fill('');
    await page.getByRole('button', { name: 'Save Home Assistant settings', exact: true }).click();
    await expect(page.getByText('Home Assistant settings saved.', { exact: true })).toBeVisible();
    expect(device.posts.at(-1)?.fields.ha_device_name).toBe('');
    await expect(name).toBeEmpty();
    await expect(name).toHaveAttribute('placeholder', 'Shower Monitor - Ground floor');
});

test('clearing the location restores the product name in the header and default', async ({
    page,
}) => {
    const device = await installDevice(page, { location: 'Ground floor' });
    await page.goto('/?location=Ground%20floor#device');
    const input = page.getByLabel('Location (optional)', { exact: true });
    await expect(input).toHaveValue('Ground floor');
    await input.fill('');
    await page.getByRole('button', { name: 'Save location', exact: true }).click();
    await expect(page.locator('.breadcrumb .device-name')).toHaveText('Shower Monitor');
    await expect(page).toHaveTitle('Shower Monitor v1.2.3');
    expect(device.posts.at(-1)).toEqual({ path: '/api/device/location', fields: { location: '' } });
    await navigate(page, 'Connectivity');
    await expect(
        page.getByLabel('Home Assistant device name (optional)', { exact: true }),
    ).toHaveAttribute('placeholder', 'Shower Monitor');
});

test('a failed save retains the draft and leaves the current identity unchanged until retry', async ({
    page,
}) => {
    const device = await installDevice(page);
    device.setPostFailure('/api/device/location', 'Could not save the location. Try again.');
    await page.goto('/#device');
    const form = page.getByRole('form', { name: 'Device location', exact: true });
    await form.getByLabel('Location (optional)', { exact: true }).fill('First floor');
    await form.getByRole('button', { name: 'Save location', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText('Could not save the location. Try again.');
    await expect(page.locator('.breadcrumb .device-name')).toHaveText('Shower Monitor');
    await expect(page).toHaveTitle('Shower Monitor v1.2.3');
    await expect(form.getByLabel('Location (optional)', { exact: true })).toHaveValue(
        'First floor',
    );
    device.setPostFailure('/api/device/location', null);
    await form.getByRole('button', { name: 'Save location', exact: true }).click();
    await expect(form.getByRole('status')).toContainText('Location saved.');
    await expect(page.locator('.breadcrumb .device-name')).toHaveText(
        'Shower Monitor [First floor]',
    );
});

test('location validation respects the firmware byte limit and accepts valid Unicode', async ({
    page,
}) => {
    const device = await installDevice(page);
    await page.goto('/#device');
    const form = page.getByRole('form', { name: 'Device location', exact: true });
    const input = form.getByLabel('Location (optional)', { exact: true });
    await expect(input).toHaveAttribute('maxlength', '30');
    await input.fill('ä'.repeat(16));
    await form.getByRole('button', { name: 'Save location', exact: true }).click();
    expect(device.posts).toHaveLength(0);
    await expect(input).toHaveJSProperty(
        'validationMessage',
        'Location must use at most 30 UTF-8 bytes.',
    );
    await input.fill('ä'.repeat(15));
    await form.getByRole('button', { name: 'Save location', exact: true }).click();
    await expect(form.getByRole('status')).toContainText('Location saved.');
    expect(device.posts.at(-1)?.fields.location).toBe('ä'.repeat(15));
    await input.fill('Étage 1 🛁');
    await form.getByRole('button', { name: 'Save location', exact: true }).click();
    await expect(page.locator('.breadcrumb .device-name')).toHaveText(
        'Shower Monitor [Étage 1 🛁]',
    );
});

test('drafts and pending location saves survive navigation without duplicate writes', async ({
    page,
}) => {
    const device = await installDevice(page);
    let release!: () => void;
    const pending = new Promise<void>((resolve) => (release = resolve));
    await page.route('**/api/device/location', async (route) => {
        await pending;
        await route.fallback();
    });
    await page.goto('/#device');
    const form = page.getByRole('form', { name: 'Device location', exact: true });
    await form.getByLabel('Location (optional)', { exact: true }).fill('Ground floor');
    await navigate(page, 'Overview');
    await navigate(page, 'Device');
    await expect(form.getByLabel('Location (optional)', { exact: true })).toHaveValue(
        'Ground floor',
    );
    await form.getByRole('button', { name: 'Save location', exact: true }).click();
    await expect(form.getByRole('button', { name: 'Saving…', exact: true })).toBeDisabled();
    await navigate(page, 'Overview');
    release();
    await expect(page.locator('.breadcrumb .device-name')).toHaveText(
        'Shower Monitor [Ground floor]',
    );
    expect(device.posts).toEqual([
        { path: '/api/device/location', fields: { location: 'Ground floor' } },
    ]);
});

test('long locations fit desktop and phone overview layouts in both themes', async ({ page }) => {
    await installDevice(page);
    for (const theme of ['light', 'dark']) {
        await page.goto(`/?theme=${theme}&location=${'A'.repeat(30)}`);
        await expect(page.getByRole('heading', { name: 'Overview', exact: true })).toBeVisible();
        for (const size of [
            { width: 1280, height: 720 },
            { width: 393, height: 851 },
            { width: 320, height: 640 },
        ]) {
            await page.setViewportSize(size);
            expect(
                await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth),
            ).toBe(true);
            expect(
                await page.evaluate(() => document.documentElement.scrollHeight <= innerHeight),
            ).toBe(true);
        }
        await page.screenshot({
            path: `test-results/location-overview-${theme}-${test.info().project.name}.png`,
            fullPage: true,
        });
    }
});

test('location text is displayed literally rather than interpreted as HTML', async ({ page }) => {
    const location = '<Ground & "floor">';
    await installDevice(page, { location });
    await page.goto(`/?location=${encodeURIComponent(location)}#device`);
    await expect(page.locator('.breadcrumb .device-name')).toHaveText(
        `Shower Monitor [${location}]`,
    );
    await expect(page.getByLabel('Location (optional)', { exact: true })).toHaveValue(location);
    await expect(page.locator('.breadcrumb ground')).toHaveCount(0);
    await navigate(page, 'Connectivity');
    await expect(
        page.getByLabel('Home Assistant device name (optional)', { exact: true }),
    ).toHaveAttribute('placeholder', `Shower Monitor - ${location}`);
});
