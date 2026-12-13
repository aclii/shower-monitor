import { expect, test } from '@playwright/test';
import { installDevice, navigate } from './device';

const timingFields = [
    {
        key: 'meter_check_interval_seconds',
        label: 'Meter update interval (seconds)',
        min: 1,
        max: 60,
        current: 20,
    },
    {
        key: 'sound_check_interval_seconds',
        label: 'Sound check interval (seconds)',
        min: 2,
        max: 60,
        current: 10,
    },
    {
        key: 'quiet_checks_to_end',
        label: 'Quiet/no-water checks to end session',
        min: 1,
        max: 10,
        current: 3,
    },
    {
        key: 'meter_idle_timeout_seconds',
        label: 'No meter increase timeout (seconds)',
        min: 10,
        max: 3600,
        current: 120,
    },
] as const;

test('Water session opens natively with timing, beep and independent chime settings', async ({
    page,
}) => {
    await installDevice(page);
    await page.goto('/#water-session');
    const timing = page.getByRole('form', { name: 'Water session timing', exact: true });
    const sounds = page.getByRole('form', { name: 'Water-use sounds', exact: true });
    await expect(page.getByRole('heading', { name: 'Water session', exact: true })).toBeVisible();
    for (const field of timingFields)
        await expect(timing.getByLabel(field.label, { exact: true })).toHaveValue(
            String(field.current),
        );
    await expect(sounds.getByLabel('Beep every (litres)', { exact: true })).toHaveValue('25');
    await expect(sounds.getByLabel('Beeps per alert', { exact: true })).toHaveValue('3');
    await expect(sounds.getByLabel('Beep volume (%)', { exact: true })).toHaveValue('65');
    await expect(
        sounds.getByLabel('Play ascending chime when a water session starts', { exact: true }),
    ).not.toBeChecked();
    await expect(
        sounds.getByLabel('Play descending chime when a water session ends', { exact: true }),
    ).toBeChecked();
    await page.screenshot({
        path: `test-results/water-session-${test.info().project.name}.png`,
        fullPage: true,
    });
    await page.goto('/?theme=dark#water-session');
    await expect(timing.getByLabel(timingFields[0].label, { exact: true })).toHaveValue('20');
    await expect(sounds.getByLabel('Beep volume (%)', { exact: true })).toHaveValue('65');
    await page.screenshot({
        path: `test-results/water-session-dark-${test.info().project.name}.png`,
        fullPage: true,
    });
    await page.setViewportSize({ width: 320, height: 800 });
    expect(await page.evaluate(() => document.documentElement.scrollWidth <= innerWidth)).toBe(
        true,
    );
});

test('blank timing fields restore firmware-provided defaults and persist', async ({ page }) => {
    const defaults = {
        meter_check_interval_seconds: 17,
        sound_check_interval_seconds: 13,
        quiet_checks_to_end: 5,
        meter_idle_timeout_seconds: 95,
    };
    const device = await installDevice(page, {
        sessionTiming: {
            meter_check_interval_seconds: 20,
            sound_check_interval_seconds: 10,
            quiet_checks_to_end: 3,
            meter_idle_timeout_seconds: 120,
            defaults,
        },
    });
    await page.goto('/#water-session');
    const form = page.getByRole('form', { name: 'Water session timing', exact: true });
    for (const field of timingFields) {
        const input = form.getByLabel(field.label, { exact: true });
        await expect(input).toHaveValue(String(field.current));
        await expect(input).toHaveAttribute('placeholder', String(defaults[field.key]));
        await input.fill('');
    }
    await form.getByRole('button', { name: 'Save session timing', exact: true }).click();
    await expect(form.getByRole('status')).toHaveText(
        'Session timing saved. Changes apply to the next water session.',
    );
    expect(device.posts).toEqual([
        {
            path: '/api/session/timing',
            fields: {
                meter_check_interval_seconds: '',
                sound_check_interval_seconds: '',
                quiet_checks_to_end: '',
                meter_idle_timeout_seconds: '',
            },
        },
    ]);
    for (const field of timingFields)
        await expect(form.getByLabel(field.label, { exact: true })).toHaveValue(
            String(defaults[field.key]),
        );
    await page.reload();
    for (const field of timingFields)
        await expect(form.getByLabel(field.label, { exact: true })).toHaveValue(
            String(defaults[field.key]),
        );
});

test('timing rejects out-of-range and fractional values and accepts both boundaries', async ({
    page,
}) => {
    const device = await installDevice(page);
    await page.goto('/#water-session');
    const form = page.getByRole('form', { name: 'Water session timing', exact: true });
    const save = form.getByRole('button', { name: 'Save session timing', exact: true });
    for (const field of timingFields) {
        const input = form.getByLabel(field.label, { exact: true });
        await expect(input).toHaveValue(String(field.current));
        for (const value of [field.min - 1, field.max + 1, field.min + 0.5]) {
            await input.fill(String(value));
            await save.click();
            expect(device.posts).toHaveLength(0);
            expect(await input.evaluate((node: HTMLInputElement) => node.checkValidity())).toBe(
                false,
            );
        }
        await input.fill(String(field.current));
    }
    for (const boundary of ['min', 'max'] as const) {
        for (const field of timingFields)
            await form.getByLabel(field.label, { exact: true }).fill(String(field[boundary]));
        const count = device.posts.length;
        await save.click();
        await expect.poll(() => device.posts.length).toBe(count + 1);
        await expect(form.getByRole('status')).toContainText('Session timing saved.');
        expect(device.posts[count]).toEqual({
            path: '/api/session/timing',
            fields: Object.fromEntries(
                timingFields.map((field) => [field.key, String(field[boundary])]),
            ),
        });
    }
});

test('sound settings validate values and save zero, maximums and independent chimes', async ({
    page,
}) => {
    const device = await installDevice(page);
    await page.goto('/#water-session');
    const form = page.getByRole('form', { name: 'Water-use sounds', exact: true });
    const save = form.getByRole('button', { name: 'Save beep settings', exact: true });
    for (const field of [
        { label: 'Beep every (litres)', min: 0, max: 1000000, current: 25 },
        { label: 'Beeps per alert', min: 1, max: 5, current: 3 },
        { label: 'Beep volume (%)', min: 0, max: 100, current: 65 },
    ]) {
        const input = form.getByLabel(field.label, { exact: true });
        await expect(input).toHaveValue(String(field.current));
        for (const value of [
            '',
            String(field.min - 1),
            String(field.max + 1),
            String(field.min + 0.5),
        ]) {
            await input.fill(value);
            await save.click();
            expect(device.posts).toHaveLength(0);
            expect(await input.evaluate((node: HTMLInputElement) => node.checkValidity())).toBe(
                false,
            );
        }
        await input.fill(String(field.current));
    }
    await form.getByLabel('Beep every (litres)', { exact: true }).fill('0');
    await form.getByLabel('Beeps per alert', { exact: true }).fill('1');
    await form.getByLabel('Beep volume (%)', { exact: true }).fill('0');
    await save.click();
    await expect(form.getByRole('status')).toHaveText('Beep settings saved.');
    expect(device.posts[0]).toEqual({
        path: '/api/beep/config',
        fields: {
            after_litres: '0',
            count: '1',
            volume: '0',
            session_start_chime: '0',
            session_end_chime: '1',
        },
    });
    await form.getByLabel('Beep every (litres)', { exact: true }).fill('1000000');
    await form.getByLabel('Beeps per alert', { exact: true }).fill('5');
    await form.getByLabel('Beep volume (%)', { exact: true }).fill('100');
    await form
        .getByLabel('Play ascending chime when a water session starts', { exact: true })
        .check();
    await form
        .getByLabel('Play descending chime when a water session ends', { exact: true })
        .uncheck();
    await save.click();
    await expect.poll(() => device.posts.length).toBe(2);
    expect(device.posts[1].fields).toEqual({
        after_litres: '1000000',
        count: '5',
        volume: '100',
        session_start_chime: '1',
        session_end_chime: '0',
    });
    await page.reload();
    await expect(form.getByLabel('Beep every (litres)', { exact: true })).toHaveValue('1000000');
    await expect(
        form.getByLabel('Play ascending chime when a water session starts', { exact: true }),
    ).toBeChecked();
    await expect(
        form.getByLabel('Play descending chime when a water session ends', { exact: true }),
    ).not.toBeChecked();
});

for (const settings of [
    {
        path: '/api/session/timing',
        form: 'Water session timing',
        other: 'Water-use sounds',
        save: 'Save session timing',
        otherSave: 'Save beep settings',
        reload: 'Reload session timing',
        message: 'Could not load session timing. Reload the page.',
    },
    {
        path: '/api/beep/config',
        form: 'Water-use sounds',
        other: 'Water session timing',
        save: 'Save beep settings',
        otherSave: 'Save session timing',
        reload: 'Reload beep settings',
        message: 'Could not load beep settings. Reload the page.',
    },
]) {
    test(`${settings.form} blocks saving after a load failure and supports retry`, async ({
        page,
    }) => {
        const device = await installDevice(page, {
            readFailures: { [settings.path]: settings.message },
        });
        await page.goto('/#water-session');
        const form = page.getByRole('form', { name: settings.form, exact: true });
        await expect(form.getByRole('status')).toHaveText(settings.message);
        await expect(form.getByRole('button', { name: settings.save, exact: true })).toBeDisabled();
        await expect(form.getByRole('spinbutton').first()).toBeDisabled();
        await expect(
            page
                .getByRole('form', { name: settings.other, exact: true })
                .getByRole('button', { name: settings.otherSave, exact: true }),
        ).toBeEnabled();
        expect(device.posts).toHaveLength(0);
        device.setReadFailure(settings.path, null);
        await form.getByRole('button', { name: settings.reload, exact: true }).click();
        await expect(form.getByRole('button', { name: settings.save, exact: true })).toBeEnabled();
        await expect(form.getByRole('status')).toHaveCount(0);
        await expect(form.getByRole('button', { name: settings.reload, exact: true })).toHaveCount(
            0,
        );
    });
}

test('water-session save errors stay with their forms and preserve drafts for retry', async ({
    page,
}) => {
    const device = await installDevice(page);
    await page.goto('/#water-session');
    const timing = page.getByRole('form', { name: 'Water session timing', exact: true });
    const sounds = page.getByRole('form', { name: 'Water-use sounds', exact: true });
    await expect(timing.getByLabel(timingFields[0].label, { exact: true })).toHaveValue('20');
    await expect(sounds.getByLabel('Beep every (litres)', { exact: true })).toHaveValue('25');
    await timing.getByLabel(timingFields[0].label, { exact: true }).fill('27');
    await sounds.getByLabel('Beep every (litres)', { exact: true }).fill('37');
    device.setPostFailure('/api/session/timing', 'Could not save session timing. Try again.');
    device.setPostFailure('/api/beep/config', 'Could not save beep settings. Try again.');
    await timing.getByRole('button', { name: 'Save session timing', exact: true }).click();
    await expect(timing.getByRole('status')).toHaveText(
        'Could not save session timing. Try again.',
    );
    await expect(sounds.getByRole('status')).toHaveCount(0);
    await sounds.getByRole('button', { name: 'Save beep settings', exact: true }).click();
    await expect(sounds.getByRole('status')).toHaveText('Could not save beep settings. Try again.');
    await expect(timing.getByLabel(timingFields[0].label, { exact: true })).toHaveValue('27');
    await expect(sounds.getByLabel('Beep every (litres)', { exact: true })).toHaveValue('37');
    device.setPostFailure('/api/session/timing', null);
    device.setPostFailure('/api/beep/config', null);
    await timing.getByRole('button', { name: 'Save session timing', exact: true }).click();
    await expect(timing.getByRole('status')).toContainText('Session timing saved.');
    await sounds.getByRole('button', { name: 'Save beep settings', exact: true }).click();
    await expect(sounds.getByRole('status')).toHaveText('Beep settings saved.');
});

test('water-session drafts survive refresh and history without reloading settings', async ({
    page,
}) => {
    const device = await installDevice(page);
    await page.goto('/');
    await expect(page.getByRole('article', { name: 'MQTT summary' })).toContainText('Connected');
    expect(
        device.gets.filter((path) => path === '/api/session/timing' || path === '/api/beep/config'),
    ).toHaveLength(0);
    await navigate(page, 'Water session');
    const timing = page.getByLabel(timingFields[0].label, { exact: true });
    const litres = page.getByLabel('Beep every (litres)', { exact: true });
    const chime = page.getByLabel('Play descending chime when a water session ends', {
        exact: true,
    });
    await expect(timing).toHaveValue('20');
    await expect(litres).toHaveValue('25');
    await timing.fill('27');
    await litres.fill('37');
    await chime.uncheck();
    await page.getByRole('button', { name: 'Refresh', exact: true }).click();
    await navigate(page, 'Sensors');
    await page.goBack();
    await expect(page.getByRole('heading', { name: 'Water session', exact: true })).toBeVisible();
    await expect(timing).toHaveValue('27');
    await expect(litres).toHaveValue('37');
    await expect(chime).not.toBeChecked();
    await page.goForward();
    await expect(page.getByRole('heading', { name: 'Sensors', exact: true })).toBeVisible();
    await navigate(page, 'Water session');
    await expect(timing).toHaveValue('27');
    expect(device.gets.filter((path) => path === '/api/session/timing')).toHaveLength(1);
    expect(device.gets.filter((path) => path === '/api/beep/config')).toHaveLength(1);
    expect(device.posts).toHaveLength(0);
});

test('water-session saves prevent duplicates and finish after navigating away', async ({
    page,
}) => {
    const device = await installDevice(page);
    let release!: () => void;
    const gate = new Promise<void>((resolve) => {
        release = resolve;
    });
    await page.route(/\/api\/(session\/timing|beep\/config)$/, async (route) => {
        if (route.request().method() === 'POST') await gate;
        await route.fallback();
    });
    await page.goto('/#water-session');
    const timing = page.getByRole('form', { name: 'Water session timing', exact: true });
    const sounds = page.getByRole('form', { name: 'Water-use sounds', exact: true });
    await expect(timing.getByLabel(timingFields[0].label, { exact: true })).toHaveValue('20');
    await timing.getByLabel(timingFields[0].label, { exact: true }).fill('27');
    await timing.getByRole('button', { name: 'Save session timing', exact: true }).click();
    await expect(timing.getByRole('button', { name: 'Saving…', exact: true })).toBeDisabled();
    await expect(
        sounds.getByRole('button', { name: 'Save beep settings', exact: true }),
    ).toBeEnabled();
    await sounds.getByRole('button', { name: 'Save beep settings', exact: true }).click();
    await expect(sounds.getByRole('button', { name: 'Saving…', exact: true })).toBeDisabled();
    await expect(sounds.getByRole('checkbox').first()).toBeDisabled();
    await navigate(page, 'Overview');
    release();
    await expect.poll(() => device.posts.length).toBe(2);
    await navigate(page, 'Water session');
    await expect(timing.getByRole('status')).toContainText('Session timing saved.');
    await expect(sounds.getByRole('status')).toHaveText('Beep settings saved.');
    await expect(timing.getByLabel(timingFields[0].label, { exact: true })).toHaveValue('27');
});
