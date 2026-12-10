#!/usr/bin/env node
/**
 * 从 GitHub Releases 拉取最新 `update-manifest.json`，生成 `src/data/release.json`。
 *
 * - 永远 best-effort：网络不可用、API 限流或字段缺失时，使用已提交的
 *   `src/data/release-fallback.json`。
 * - 不会因为任何原因让构建失败（exit code 恒为 0，除非使用 --self-test 且断言失败）。
 * - 保留顶层 `mirrors` 与资产级 `directMirrors`（来自 fallback / 既有 release.json）。
 * - Windows 资产若存在 `DeskMate-v<ver>-windows-x64-setup.exe`，自动设为 primary
 *   （format: "EXE"，badge: "推荐 · 内置虚拟屏驱动"），并将便携 `.zip` 移入 extras
 *   （badge: "绿色便携版"）；否则优雅回退为 `.zip` 主下载，零坏链。
 */
import assert from 'node:assert/strict';
import { readFileSync, writeFileSync, existsSync, mkdirSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath, pathToFileURL } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const websiteRoot = resolve(here, '..');
const dataDir = join(websiteRoot, 'src/data');
const fallbackPath = join(dataDir, 'release-fallback.json');
const outPath = join(dataDir, 'release.json');

const REPO = process.env.DESKMATE_REPO || 'SupremacySakura/desk-mate';
const TOKEN = process.env.GITHUB_TOKEN || process.env.GH_TOKEN || '';

const DEFAULT_MIRRORS = [
	{ id: 'github', label: 'GitHub 官方直连', prefix: '' },
	{ id: 'mirror-1', label: '国内加速线路 1（推荐）', prefix: 'https://ghfast.top/' },
	{ id: 'mirror-2', label: '国内加速线路 2（备用）', prefix: 'https://gh-proxy.com/' },
];

const log = (msg) => console.log(`[sync-release] ${msg}`);
const warn = (msg) => console.warn(`[sync-release] WARN ${msg}`);

function loadJsonIfExists(path) {
	if (!existsSync(path)) return null;
	try {
		return JSON.parse(readFileSync(path, 'utf8'));
	} catch {
		return null;
	}
}

function loadFallback() {
	return JSON.parse(readFileSync(fallbackPath, 'utf8'));
}

function headers() {
	const h = {
		accept: 'application/vnd.github+json',
		'user-agent': 'deskmate-website-sync-release',
		'x-github-api-version': '2022-11-28',
	};
	if (TOKEN) h.authorization = `Bearer ${TOKEN}`;
	return h;
}

async function fetchJson(url) {
	const res = await fetch(url, { headers: headers() });
	if (!res.ok) throw new Error(`HTTP ${res.status} ${url}`);
	return res.json();
}

async function fetchText(url) {
	const res = await fetch(url, { headers: headers() });
	if (!res.ok) throw new Error(`HTTP ${res.status} ${url}`);
	return res.text();
}

export function parseShaSidecar(text) {
	const first = String(text).trim().split(/\s+/)[0];
	return /^[0-9a-f]{64}$/i.test(first) ? first.toLowerCase() : null;
}

export function fileNameFromUrl(url) {
	try {
		return decodeURIComponent(new URL(url).pathname.split('/').pop() || '');
	} catch {
		return '';
	}
}

export function isHttpsUrl(value) {
	if (typeof value !== 'string') return false;
	const trimmed = value.trim();
	if (!trimmed) return false;
	try {
		return new URL(trimmed).protocol === 'https:';
	} catch {
		return false;
	}
}

export function normalizeMirrors(list) {
	if (!Array.isArray(list)) return [];
	return list
		.filter((item) => {
			if (!item || typeof item.id !== 'string' || typeof item.label !== 'string') return false;
			if (!item.id.trim() || !item.label.trim()) return false;
			const prefix = typeof item.prefix === 'string' ? item.prefix.trim() : '';
			return prefix === '' || isHttpsUrl(prefix);
		})
		.map((item) => ({
			id: item.id.trim(),
			label: item.label.trim(),
			prefix: typeof item.prefix === 'string' ? item.prefix.trim() : '',
		}));
}

function normalizeDirectMirrors(list) {
	if (!Array.isArray(list)) return [];
	return list
		.filter((item) => item && typeof item.label === 'string' && item.label.trim() && isHttpsUrl(item.url))
		.map((item) => ({ label: item.label.trim(), url: item.url.trim() }));
}

function pickDirectMirrors(platformKey, slot, fileName, fallback, existing) {
	// 优先保留既有 release.json 中针对同一文件名配置的直链，其次继承 fallback 对应槽位配置。
	const existingPlatform = existing?.platforms?.[platformKey];
	if (existingPlatform) {
		const candidates = [existingPlatform.primary, ...(existingPlatform.extras || [])].filter(Boolean);
		const byFile = candidates.find((entry) => entry.file === fileName && normalizeDirectMirrors(entry.directMirrors).length > 0);
		if (byFile) return normalizeDirectMirrors(byFile.directMirrors);
	}
	const fallbackPlatform = fallback?.platforms?.[platformKey];
	if (fallbackPlatform) {
		if (slot === 'primary' && normalizeDirectMirrors(fallbackPlatform.primary?.directMirrors).length > 0) {
			return normalizeDirectMirrors(fallbackPlatform.primary.directMirrors);
		}
		if (slot === 'extra' && Array.isArray(fallbackPlatform.extras)) {
			const withMirrors = fallbackPlatform.extras.find((e) => normalizeDirectMirrors(e.directMirrors).length > 0);
			if (withMirrors) return normalizeDirectMirrors(withMirrors.directMirrors);
		}
	}
	return [];
}

function formatFromFileName(fileName) {
	if (fileName.endsWith('.dmg')) return 'DMG';
	if (fileName.endsWith('.exe')) return 'EXE';
	if (fileName.endsWith('.zip')) return 'ZIP';
	if (fileName.endsWith('.apk')) return 'APK';
	if (fileName.endsWith('.hap')) return 'HAP（未签名）';
	return '文件';
}

export function buildReleasePayload({ release, manifest, sidecars, fallback, existing = null, repo = REPO }) {
	const tag = release.tag_name;
	if (!tag) throw new Error('missing tag_name');

	const version = manifest.version || tag.replace(/^v/, '');
	const fallbackMatchesVersion = Boolean(fallback?.version && version === fallback.version);
	const assets = Array.isArray(release.assets) ? release.assets : [];
	const downloadBase =
		manifest.release_url && manifest.release_url.includes('/releases/download/')
			? manifest.release_url.replace(/\/$/, '')
			: `https://github.com/${repo}/releases/download/${tag}`;
	const assetByName = new Map(assets.map((a) => [a.name, a]));

	function manifestKeyFor(fileName) {
		if (fileName.includes('macos-arm64')) return 'macos-arm64';
		if (fileName.includes('macos-x86_64')) return 'macos-x86_64';
		if (fileName.includes('windows-x64')) return 'windows-x64';
		if (fileName.endsWith('.apk')) return 'android';
		if (fileName.endsWith('.hap')) return 'harmonyos';
		return 'macos-arm64';
	}

	function resolveAsset(fileName, manifestEntry, { platformKey, slot, formatOverride, badge } = {}) {
		const resolvedPlatform = platformKey || manifestKeyFor(fileName);
		const asset = assetByName.get(fileName);
		const url = asset?.browser_download_url || `${downloadBase}/${fileName}`;
		const sha256 =
			sidecars.get(fileName) ||
			manifestEntry?.sha256 ||
			(fallbackMatchesVersion ? fallback.platforms[resolvedPlatform]?.primary?.sha256 : null) ||
			null;
		const directMirrors = pickDirectMirrors(resolvedPlatform, slot || 'primary', fileName, fallback, existing);
		return {
			file: fileName,
			url,
			size: asset?.size ?? manifestEntry?.size ?? 0,
			sha256,
			format: formatOverride || formatFromFileName(fileName),
			...(badge ? { badge } : {}),
			...(manifestEntry?.signature ? { signature: manifestEntry.signature } : {}),
			directMirrors,
		};
	}

	const artifacts = manifest.artifacts || {};
	const platforms = structuredClone(fallback.platforms);

	// macOS：DMG 为主，ZIP 作为自动更新包补充。
	for (const key of ['macos-arm64', 'macos-x86_64']) {
		const zipName = fileNameFromUrl(artifacts[key]?.url || '');
		const dmgName = zipName.replace(/\.zip$/, '.dmg');
		const p = platforms[key];
		p.primary = resolveAsset(dmgName, null, { platformKey: key, slot: 'primary' });
		p.extras = zipName ? [resolveAsset(zipName, artifacts[key], { platformKey: key, slot: 'extra' })] : [];
	}

	// Windows：若 Release 包含 -setup.exe 安装器，将其升为 primary，便携 .zip 移入 extras；否则优雅回退保持 .zip 为 primary。
	const setupExeName = `DeskMate-v${version}-windows-x64-setup.exe`;
	const winZipName = fileNameFromUrl(artifacts['windows-x64']?.url || '') || `DeskMate-v${version}-windows-x64.zip`;
	if (assetByName.has(setupExeName)) {
		platforms['windows-x64'].primary = resolveAsset(setupExeName, artifacts['windows-x64-setup'] || null, {
			platformKey: 'windows-x64',
			slot: 'primary',
			formatOverride: 'EXE',
			badge: '推荐 · 内置虚拟屏驱动',
		});
		platforms['windows-x64'].extras = winZipName
			? [
					resolveAsset(winZipName, artifacts['windows-x64'], {
						platformKey: 'windows-x64',
						slot: 'extra',
						formatOverride: 'ZIP',
						badge: '绿色便携版',
					}),
				]
			: [];
		platforms['windows-x64'].notes =
			'推荐下载安装器（.exe）：内置静默安装 Parsec VDD 虚拟屏驱动并自动注册开始菜单/卸载项；也可选择右侧绿色便携版 .zip，解压后直接运行「桌伴副屏.exe」。';
	} else {
		platforms['windows-x64'].primary = resolveAsset(winZipName, artifacts['windows-x64'], {
			platformKey: 'windows-x64',
			slot: 'primary',
		});
		platforms['windows-x64'].extras = [];
	}

	platforms.android.primary = resolveAsset(fileNameFromUrl(artifacts.android?.url || ''), artifacts.android, {
		platformKey: 'android',
		slot: 'primary',
	});
	platforms.harmonyos.primary = resolveAsset(fileNameFromUrl(artifacts.harmonyos?.url || ''), artifacts.harmonyos, {
		platformKey: 'harmonyos',
		slot: 'primary',
	});

	const rawMirrors =
		Array.isArray(fallback.mirrors) && fallback.mirrors.length > 0
			? fallback.mirrors
			: Array.isArray(existing?.mirrors) && existing.mirrors.length > 0
				? existing.mirrors
				: DEFAULT_MIRRORS;
	const mirrors = normalizeMirrors(rawMirrors);

	return {
		schema: 1,
		source: 'github-release',
		version,
		tag,
		publishedAt: manifest.published_at || release.published_at || fallback.publishedAt,
		releaseUrl: release.html_url || `https://github.com/${repo}/releases/tag/${tag}`,
		downloadBase,
		notes: manifest.notes || fallback.notes,
		highlights: fallback.highlights,
		mirrors,
		platforms,
	};
}

async function buildFromRemote() {
	const release = await fetchJson(`https://api.github.com/repos/${REPO}/releases/latest`);
	const tag = release.tag_name;
	if (!tag) throw new Error('missing tag_name');

	const assets = Array.isArray(release.assets) ? release.assets : [];
	const manifestAsset = assets.find((a) => a.name === 'update-manifest.json');
	if (!manifestAsset) throw new Error('update-manifest.json asset not found');

	const manifest = await fetchJson(manifestAsset.browser_download_url);
	const fallback = loadFallback();
	const existing = loadJsonIfExists(outPath);

	const sidecars = new Map();
	for (const asset of assets) {
		if (!asset.name.endsWith('.sha256')) continue;
		try {
			const sha = parseShaSidecar(await fetchText(asset.browser_download_url));
			if (sha) sidecars.set(asset.name.replace(/\.sha256$/, ''), sha);
		} catch (error) {
			warn(`读取 ${asset.name} 失败：${error instanceof Error ? error.message : error}`);
		}
	}

	return buildReleasePayload({ release, manifest, sidecars, fallback, existing });
}

function runSelfTest() {
	const fallback = loadFallback();
	assert.equal(fallback.schema, 1);
	assert.equal(fallback.mirrors.length, 3);
	assert.equal(fallback.mirrors[0].id, 'github');
	assert.equal(fallback.mirrors[1].prefix, 'https://ghfast.top/');
	assert.equal(fallback.mirrors[2].prefix, 'https://gh-proxy.com/');

	const baseManifest = {
		version: '1.19.0',
		published_at: '2026-12-12T00:00:00Z',
		release_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0',
		notes: 'v1.19.0 release',
		artifacts: {
			'macos-arm64': {
				url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-macos-arm64.zip',
				sha256: 'a'.repeat(64),
				size: 1350000,
				signature: 'sig-arm64',
			},
			'macos-x86_64': {
				url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-macos-x86_64.zip',
				sha256: 'b'.repeat(64),
				size: 1440000,
				signature: 'sig-x86',
			},
			'windows-x64': {
				url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-windows-x64.zip',
				sha256: 'c'.repeat(64),
				size: 13800000,
				signature: 'sig-win',
			},
			android: {
				url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-android.apk',
				sha256: 'd'.repeat(64),
				size: 1280000,
				signature: 'sig-apk',
			},
			harmonyos: {
				url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-harmonyos-unsigned.hap',
				sha256: 'e'.repeat(64),
				size: 2770000,
				signature: 'sig-hap',
			},
		},
	};

	const sidecars = new Map([
		['DeskMate-v1.19.0-macos-arm64.dmg', '1'.repeat(64)],
		['DeskMate-v1.19.0-macos-x86_64.dmg', '2'.repeat(64)],
		['DeskMate-v1.19.0-windows-x64-setup.exe', '3'.repeat(64)],
	]);

	const existingWithDirect = {
		platforms: {
			'windows-x64': {
				primary: {
					file: 'DeskMate-v1.19.0-windows-x64-setup.exe',
					directMirrors: [{ label: 'CNB 国内镜像', url: 'https://cnb.cool/deskmate/setup.exe' }],
				},
			},
		},
	};

	// Case 1: With -setup.exe present + existing directMirrors preserved
	const withSetup = buildReleasePayload({
		release: {
			tag_name: 'v1.19.0',
			assets: [
				{
					name: 'DeskMate-v1.19.0-windows-x64-setup.exe',
					browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-windows-x64-setup.exe',
					size: 15000000,
				},
				{
					name: 'DeskMate-v1.19.0-windows-x64.zip',
					browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-windows-x64.zip',
					size: 13800000,
				},
			],
		},
		manifest: baseManifest,
		sidecars,
		fallback,
		existing: existingWithDirect,
	});
	assert.equal(withSetup.mirrors.length, 3);
	assert.equal(withSetup.platforms['windows-x64'].primary.file, 'DeskMate-v1.19.0-windows-x64-setup.exe');
	assert.equal(withSetup.platforms['windows-x64'].primary.format, 'EXE');
	assert.equal(withSetup.platforms['windows-x64'].primary.badge, '推荐 · 内置虚拟屏驱动');
	assert.equal(withSetup.platforms['windows-x64'].primary.sha256, '3'.repeat(64));
	assert.deepEqual(withSetup.platforms['windows-x64'].primary.directMirrors, [
		{ label: 'CNB 国内镜像', url: 'https://cnb.cool/deskmate/setup.exe' },
	]);
	assert.equal(withSetup.platforms['windows-x64'].extras.length, 1);
	assert.equal(withSetup.platforms['windows-x64'].extras[0].file, 'DeskMate-v1.19.0-windows-x64.zip');
	assert.equal(withSetup.platforms['windows-x64'].extras[0].badge, '绿色便携版');

	// Case 2: Without -setup.exe (v1.18.1 compatibility) -> graceful fallback to .zip as primary
	const withoutSetup = buildReleasePayload({
		release: {
			tag_name: 'v1.19.0',
			assets: [
				{
					name: 'DeskMate-v1.19.0-windows-x64.zip',
					browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-windows-x64.zip',
					size: 13800000,
				},
			],
		},
		manifest: baseManifest,
		sidecars,
		fallback,
	});
	assert.equal(withoutSetup.platforms['windows-x64'].primary.file, 'DeskMate-v1.19.0-windows-x64.zip');
	assert.equal(withoutSetup.platforms['windows-x64'].primary.format, 'ZIP');
	assert.equal(withoutSetup.platforms['windows-x64'].extras.length, 0);

	// Case 3: Cross-version missing .dmg.sha256 sidecar must NOT fall back to older fallback sha256
	const crossVersionMissingSha = buildReleasePayload({
		release: { tag_name: 'v1.19.0', assets: [] },
		manifest: baseManifest,
		sidecars: new Map([['DeskMate-v1.19.0-macos-arm64.dmg', '1'.repeat(64)]]),
		fallback,
	});
	assert.equal(crossVersionMissingSha.platforms['macos-arm64'].primary.sha256, '1'.repeat(64));
	assert.equal(crossVersionMissingSha.platforms['macos-x86_64'].primary.sha256, null);

	// Case 4: Same-version missing sidecar MAY fall back to matching-version fallback sha256
	const sameVersionMissingSha = buildReleasePayload({
		release: { tag_name: fallback.tag, assets: [] },
		manifest: { ...baseManifest, version: fallback.version },
		sidecars: new Map(),
		fallback,
	});
	assert.equal(
		sameVersionMissingSha.platforms['macos-x86_64'].primary.sha256,
		fallback.platforms['macos-x86_64'].primary.sha256
	);

	// Case 5: Non-HTTPS mirror.prefix and directMirrors[].url are ignored
	const sanitized = buildReleasePayload({
		release: { tag_name: 'v1.19.0', assets: [] },
		manifest: baseManifest,
		sidecars,
		fallback: {
			...fallback,
			mirrors: [
				...fallback.mirrors,
				{ id: 'bad-http', label: 'HTTP Mirror', prefix: 'http://insecure.example.com/' },
				{ id: 'bad-js', label: 'XSS Mirror', prefix: 'javascript:alert(1)' },
			],
		},
		existing: {
			platforms: {
				android: {
					primary: {
						file: 'DeskMate-v1.19.0-android.apk',
						directMirrors: [
							{ label: 'Valid CNB', url: 'https://cnb.cool/deskmate/app.apk' },
							{ label: 'Bad HTTP', url: 'http://insecure.example.com/app.apk' },
							{ label: 'Bad JS', url: 'javascript:alert(1)' },
							{ label: 'Bad Data', url: 'data:text/plain,evil' },
						],
					},
				},
			},
		},
	});
	assert.equal(sanitized.mirrors.length, 3);
	assert.deepEqual(sanitized.platforms.android.primary.directMirrors, [
		{ label: 'Valid CNB', url: 'https://cnb.cool/deskmate/app.apk' },
	]);

	console.log('PASS sync-release-data self-test');
}

async function main() {
	if (process.argv.includes('--self-test')) {
		runSelfTest();
		return;
	}

	mkdirSync(dataDir, { recursive: true });
	let payload;
	try {
		payload = await buildFromRemote();
		log(`已从 GitHub Release ${payload.tag} 生成 release.json`);
	} catch (error) {
		warn(`拉取最新 Release 失败，改用 release-fallback.json：${error instanceof Error ? error.message : error}`);
		payload = loadFallback();
		payload.source = 'fallback';
	}

	if (!existsSync(outPath) || readFileSync(outPath, 'utf8') !== `${JSON.stringify(payload, null, '\t')}\n`) {
		writeFileSync(outPath, `${JSON.stringify(payload, null, '\t')}\n`, 'utf8');
		log('release.json 已写入');
	} else {
		log('release.json 已是最新，跳过写入');
	}
}

if (process.argv[1] && import.meta.url === pathToFileURL(resolve(process.argv[1])).href) {
	await main();
}
