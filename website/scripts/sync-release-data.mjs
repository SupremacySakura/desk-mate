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
const UNAVAILABLE_REASON = '本版本暂未提供';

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

	const hasReleaseAssets = assets.length > 0;

	function findMatchingAssetName(predicate) {
		const matched = assets.find((asset) => asset && typeof asset.name === 'string' && predicate(asset.name));
		return matched ? matched.name : '';
	}

	function manifestUrlMatchesFile(manifestEntry, fileName) {
		return Boolean(
			fileName &&
				manifestEntry &&
				isHttpsUrl(manifestEntry.url) &&
				fileNameFromUrl(manifestEntry.url) === fileName
		);
	}

	function assetExists(fileName, manifestEntry) {
		if (!fileName) return false;
		if (hasReleaseAssets) return assetByName.has(fileName);
		return manifestUrlMatchesFile(manifestEntry, fileName);
	}

	function markUnavailable(platform) {
		platform.available = false;
		platform.unavailableReason = UNAVAILABLE_REASON;
		platform.primary = null;
		platform.extras = [];
	}

	function markAvailable(platform, primary, extras = []) {
		platform.available = true;
		delete platform.unavailableReason;
		platform.primary = primary;
		platform.extras = extras;
	}

	function findFallbackSha256(fallbackPlatform, fileName) {
		if (!fallbackPlatform || !fileName) return null;
		const candidates = [
			fallbackPlatform.primary,
			...(Array.isArray(fallbackPlatform.extras) ? fallbackPlatform.extras : []),
		];
		const matched = candidates.find((entry) => entry && entry.file === fileName && entry.sha256);
		return matched?.sha256 || null;
	}

	function resolveAsset(fileName, manifestEntry, { platformKey, slot, formatOverride, badge } = {}) {
		if (!fileName) return null;
		const resolvedPlatform = platformKey || manifestKeyFor(fileName);
		const asset = assetByName.get(fileName);
		const matchingManifest = manifestUrlMatchesFile(manifestEntry, fileName) ? manifestEntry : null;
		const url =
			asset?.browser_download_url ||
			(matchingManifest ? matchingManifest.url.trim() : `${downloadBase}/${fileName}`);
		const sha256 =
			sidecars.get(fileName) ||
			matchingManifest?.sha256 ||
			(fallbackMatchesVersion ? findFallbackSha256(fallback.platforms?.[resolvedPlatform], fileName) : null) ||
			null;
		const directMirrors = pickDirectMirrors(resolvedPlatform, slot || 'primary', fileName, fallback, existing);
		return {
			file: fileName,
			url,
			size: asset?.size ?? matchingManifest?.size ?? 0,
			sha256,
			format: formatOverride || formatFromFileName(fileName),
			...(badge ? { badge } : {}),
			...(matchingManifest?.signature ? { signature: matchingManifest.signature } : {}),
			directMirrors,
		};
	}

	const artifacts = manifest.artifacts || {};
	const platforms = structuredClone(fallback.platforms);

	// macOS：优先 DMG 为主、ZIP 为辅；缺少 DMG 时将 ZIP 升为 primary；两者均缺失则标记 available: false，绝不生成 404 链接。
	for (const key of ['macos-arm64', 'macos-x86_64']) {
		const p = platforms[key];
		const artifact = artifacts[key];
		const manifestFileName = fileNameFromUrl(artifact?.url || '');
		const manifestZip = manifestFileName.endsWith('.zip') ? manifestFileName : '';
		const manifestDmg = manifestFileName.endsWith('.dmg')
			? manifestFileName
			: manifestZip
				? manifestZip.replace(/\.zip$/, '.dmg')
				: '';

		const zipName =
			(hasReleaseAssets
				? (manifestZip && assetByName.has(manifestZip) ? manifestZip : '') ||
					(assetByName.has(`DeskMate-v${version}-${key}.zip`) ? `DeskMate-v${version}-${key}.zip` : '') ||
					findMatchingAssetName((name) => name.includes(key) && name.endsWith('.zip'))
				: manifestZip);
		const dmgCandidate =
			(hasReleaseAssets
				? (manifestDmg && assetByName.has(manifestDmg) ? manifestDmg : '') ||
					(assetByName.has(`DeskMate-v${version}-${key}.dmg`) ? `DeskMate-v${version}-${key}.dmg` : '') ||
					findMatchingAssetName((name) => name.includes(key) && name.endsWith('.dmg'))
				: manifestDmg);

		const dmgManifest = manifestFileName.endsWith('.dmg') && manifestFileName === dmgCandidate ? artifact : null;
		const zipManifest = manifestFileName.endsWith('.zip') && manifestFileName === zipName ? artifact : null;
		const dmgExists = assetExists(dmgCandidate, dmgManifest);
		const zipExists = assetExists(zipName, zipManifest);

		if (dmgExists && zipExists) {
			markAvailable(
				p,
				resolveAsset(dmgCandidate, dmgManifest, { platformKey: key, slot: 'primary' }),
				[resolveAsset(zipName, zipManifest, { platformKey: key, slot: 'extra' })].filter(Boolean)
			);
		} else if (zipExists) {
			markAvailable(p, resolveAsset(zipName, zipManifest, { platformKey: key, slot: 'primary' }), []);
		} else if (dmgExists) {
			markAvailable(p, resolveAsset(dmgCandidate, dmgManifest, { platformKey: key, slot: 'primary' }), []);
		} else {
			markUnavailable(p);
		}
	}

	// Windows：若存在 -setup.exe 安装器，升为 primary，便携 .zip 移入 extras；否则回退为 .zip；两者均缺失则标记 available: false。
	const winPlatform = platforms['windows-x64'];
	const setupCandidate =
		fileNameFromUrl(artifacts['windows-x64-setup']?.url || '') || `DeskMate-v${version}-windows-x64-setup.exe`;
	const winZipCandidate =
		fileNameFromUrl(artifacts['windows-x64']?.url || '') ||
		(assetByName.has(`DeskMate-v${version}-windows-x64.zip`) ? `DeskMate-v${version}-windows-x64.zip` : '') ||
		findMatchingAssetName((name) => name.includes('windows-x64') && name.endsWith('.zip'));
	const setupExists = assetExists(setupCandidate, artifacts['windows-x64-setup'] || null);
	const winZipExists = assetExists(winZipCandidate, artifacts['windows-x64']);

	if (setupExists) {
		markAvailable(
			winPlatform,
			resolveAsset(setupCandidate, artifacts['windows-x64-setup'] || null, {
				platformKey: 'windows-x64',
				slot: 'primary',
				formatOverride: 'EXE',
				badge: '推荐 · 内置虚拟屏驱动',
			}),
			winZipExists
				? [
						resolveAsset(winZipCandidate, artifacts['windows-x64'], {
							platformKey: 'windows-x64',
							slot: 'extra',
							formatOverride: 'ZIP',
							badge: '绿色便携版',
						}),
					].filter(Boolean)
				: []
		);
		winPlatform.notes =
			'推荐下载安装器（.exe）：内置静默安装 Parsec VDD 虚拟屏驱动并自动注册开始菜单/卸载项；也可选择右侧绿色便携版 .zip，解压后直接运行「桌伴副屏.exe」。';
	} else if (winZipExists) {
		markAvailable(
			winPlatform,
			resolveAsset(winZipCandidate, artifacts['windows-x64'], {
				platformKey: 'windows-x64',
				slot: 'primary',
			}),
			[]
		);
	} else {
		markUnavailable(winPlatform);
	}

	// Android / HarmonyOS：仅在真实资产存在时生成下载链接。
	const androidName =
		fileNameFromUrl(artifacts.android?.url || '') ||
		(assetByName.has(`DeskMate-v${version}-android.apk`) ? `DeskMate-v${version}-android.apk` : '') ||
		findMatchingAssetName((name) => name.endsWith('.apk'));
	if (assetExists(androidName, artifacts.android)) {
		markAvailable(
			platforms.android,
			resolveAsset(androidName, artifacts.android, { platformKey: 'android', slot: 'primary' }),
			[]
		);
	} else {
		markUnavailable(platforms.android);
	}

	const harmonyName =
		fileNameFromUrl(artifacts.harmonyos?.url || '') ||
		(assetByName.has(`DeskMate-v${version}-harmonyos-unsigned.hap`)
			? `DeskMate-v${version}-harmonyos-unsigned.hap`
			: '') ||
		findMatchingAssetName((name) => name.endsWith('.hap'));
	if (assetExists(harmonyName, artifacts.harmonyos)) {
		markAvailable(
			platforms.harmonyos,
			resolveAsset(harmonyName, artifacts.harmonyos, { platformKey: 'harmonyos', slot: 'primary' }),
			[]
		);
	} else {
		markUnavailable(platforms.harmonyos);
	}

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

	function assertNoBrokenUrls(payload) {
		for (const [key, platform] of Object.entries(payload.platforms)) {
			if (platform.available) {
				assert.ok(platform.primary, `${key} marked available must have primary`);
				assert.ok(platform.primary.file, `${key} primary.file must not be empty`);
				assert.ok(isHttpsUrl(platform.primary.url), `${key} primary.url must be HTTPS`);
				assert.ok(!platform.primary.url.endsWith('/'), `${key} primary.url must not end with '/': ${platform.primary.url}`);
				for (const extra of platform.extras || []) {
					assert.ok(extra.file, `${key} extra.file must not be empty`);
					assert.ok(isHttpsUrl(extra.url), `${key} extra.url must be HTTPS`);
					assert.ok(!extra.url.endsWith('/'), `${key} extra.url must not end with '/': ${extra.url}`);
				}
			} else {
				assert.equal(platform.primary, null, `${key} unavailable primary must be null`);
				assert.deepEqual(platform.extras, [], `${key} unavailable extras must be empty`);
				assert.equal(platform.unavailableReason, UNAVAILABLE_REASON);
			}
		}
	}

	// Case 3: Cross-version missing .dmg.sha256 sidecar must NOT fall back to older fallback sha256
	const fullAssets = [
		{
			name: 'DeskMate-v1.19.0-macos-arm64.dmg',
			browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-macos-arm64.dmg',
			size: 1350000,
		},
		{
			name: 'DeskMate-v1.19.0-macos-arm64.zip',
			browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-macos-arm64.zip',
			size: 1300000,
		},
		{
			name: 'DeskMate-v1.19.0-macos-x86_64.dmg',
			browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-macos-x86_64.dmg',
			size: 1440000,
		},
		{
			name: 'DeskMate-v1.19.0-macos-x86_64.zip',
			browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-macos-x86_64.zip',
			size: 1400000,
		},
	];
	const crossVersionMissingSha = buildReleasePayload({
		release: { tag_name: 'v1.19.0', assets: fullAssets },
		manifest: baseManifest,
		sidecars: new Map([['DeskMate-v1.19.0-macos-arm64.dmg', '1'.repeat(64)]]),
		fallback,
	});
	assert.equal(crossVersionMissingSha.platforms['macos-arm64'].available, true);
	assert.equal(crossVersionMissingSha.platforms['macos-arm64'].primary.file, 'DeskMate-v1.19.0-macos-arm64.dmg');
	assert.equal(crossVersionMissingSha.platforms['macos-arm64'].primary.sha256, '1'.repeat(64));
	assert.equal(crossVersionMissingSha.platforms['macos-arm64'].extras.length, 1);
	assert.equal(crossVersionMissingSha.platforms['macos-arm64'].extras[0].file, 'DeskMate-v1.19.0-macos-arm64.zip');
	assert.equal(crossVersionMissingSha.platforms['macos-x86_64'].available, true);
	assert.equal(crossVersionMissingSha.platforms['macos-x86_64'].primary.sha256, null);
	assertNoBrokenUrls(crossVersionMissingSha);

	// Case 4: Same-version missing sidecar MAY fall back to matching-version fallback sha256
	const sameVersionFallback = structuredClone(fallback);
	sameVersionFallback.platforms['macos-x86_64'] = {
		label: 'macOS Intel',
		os: 'macOS 15.0+ · x86_64',
		available: true,
		primary: {
			file: `DeskMate-${fallback.tag}-macos-x86_64.dmg`,
			url: `https://github.com/SupremacySakura/desk-mate/releases/download/${fallback.tag}/DeskMate-${fallback.tag}-macos-x86_64.dmg`,
			size: 1,
			sha256: 'f'.repeat(64),
			format: 'DMG',
			directMirrors: [],
		},
		extras: [],
		notes: '',
	};
	const sameVersionMissingSha = buildReleasePayload({
		release: {
			tag_name: fallback.tag,
			assets: [
				{
					name: `DeskMate-${fallback.tag}-macos-x86_64.dmg`,
					browser_download_url: `https://github.com/SupremacySakura/desk-mate/releases/download/${fallback.tag}/DeskMate-${fallback.tag}-macos-x86_64.dmg`,
					size: 1,
				},
			],
		},
		manifest: {
			...baseManifest,
			version: fallback.version,
			artifacts: {
				'macos-x86_64': {
					url: `https://github.com/SupremacySakura/desk-mate/releases/download/${fallback.tag}/DeskMate-${fallback.tag}-macos-x86_64.zip`,
				},
			},
		},
		sidecars: new Map(),
		fallback: sameVersionFallback,
	});
	assert.equal(sameVersionMissingSha.platforms['macos-x86_64'].primary.sha256, 'f'.repeat(64));
	assertNoBrokenUrls(sameVersionMissingSha);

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
	assertNoBrokenUrls(sanitized);

	// Case 6: v2.3.0 scenario — missing macos-x86_64 assets produces available: false, primary: null, zero 404 URLs
	const v230Manifest = {
		version: '2.3.0',
		published_at: '2026-12-25T11:30:00Z',
		release_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0',
		notes: 'v2.3.0',
		artifacts: {
			'macos-arm64': {
				url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-macos-arm64.zip',
				sha256: 'a'.repeat(64),
				size: 2000000,
			},
			'windows-x64': {
				url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-windows-x64.zip',
				sha256: 'c'.repeat(64),
				size: 15000000,
			},
			android: {
				url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-android.apk',
				sha256: 'd'.repeat(64),
				size: 1500000,
			},
			harmonyos: {
				url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-harmonyos-unsigned.hap',
				sha256: 'e'.repeat(64),
				size: 3000000,
			},
		},
	};
	const v230MissingIntel = buildReleasePayload({
		release: {
			tag_name: 'v2.3.0',
			assets: [
				{
					name: 'DeskMate-v2.3.0-macos-arm64.dmg',
					browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-macos-arm64.dmg',
					size: 2100000,
				},
				{
					name: 'DeskMate-v2.3.0-macos-arm64.zip',
					browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-macos-arm64.zip',
					size: 2000000,
				},
				{
					name: 'DeskMate-v2.3.0-windows-x64-setup.exe',
					browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-windows-x64-setup.exe',
					size: 16000000,
				},
				{
					name: 'DeskMate-v2.3.0-windows-x64.zip',
					browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-windows-x64.zip',
					size: 15000000,
				},
				{
					name: 'DeskMate-v2.3.0-android.apk',
					browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-android.apk',
					size: 1500000,
				},
				{
					name: 'DeskMate-v2.3.0-harmonyos-unsigned.hap',
					browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-harmonyos-unsigned.hap',
					size: 3000000,
				},
			],
		},
		manifest: v230Manifest,
		sidecars: new Map(),
		fallback,
	});
	assert.equal(v230MissingIntel.platforms['macos-arm64'].available, true);
	assert.equal(v230MissingIntel.platforms['macos-x86_64'].available, false);
	assert.equal(v230MissingIntel.platforms['macos-x86_64'].primary, null);
	assert.deepEqual(v230MissingIntel.platforms['macos-x86_64'].extras, []);
	assert.equal(v230MissingIntel.platforms['macos-x86_64'].unavailableReason, UNAVAILABLE_REASON);
	assertNoBrokenUrls(v230MissingIntel);

	// Case 7: Stale manifest.artifacts['macos-x86_64'] absent from release.assets must still mark unavailable
	const staleIntelManifest = buildReleasePayload({
		release: {
			tag_name: 'v2.3.0',
			assets: [
				{
					name: 'DeskMate-v2.3.0-macos-arm64.dmg',
					browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0/DeskMate-v2.3.0-macos-arm64.dmg',
					size: 2100000,
				},
			],
		},
		manifest: {
			...baseManifest,
			version: '2.3.0',
			release_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0',
		},
		sidecars: new Map(),
		fallback,
	});
	assert.equal(staleIntelManifest.platforms['macos-arm64'].available, true);
	assert.equal(staleIntelManifest.platforms['macos-arm64'].primary.file, 'DeskMate-v2.3.0-macos-arm64.dmg');
	assert.deepEqual(staleIntelManifest.platforms['macos-arm64'].extras, []);
	assert.equal(staleIntelManifest.platforms['macos-x86_64'].available, false);
	assert.equal(staleIntelManifest.platforms['windows-x64'].available, false);
	assert.equal(staleIntelManifest.platforms.android.available, false);
	assert.equal(staleIntelManifest.platforms.harmonyos.available, false);
	assertNoBrokenUrls(staleIntelManifest);

	// Case 8: Missing .dmg with .zip-only macOS asset promotes .zip to primary
	const zipOnlyMac = buildReleasePayload({
		release: {
			tag_name: 'v1.19.0',
			assets: [
				{
					name: 'DeskMate-v1.19.0-macos-x86_64.zip',
					browser_download_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v1.19.0/DeskMate-v1.19.0-macos-x86_64.zip',
					size: 1440000,
				},
			],
		},
		manifest: baseManifest,
		sidecars: new Map(),
		fallback,
	});
	assert.equal(zipOnlyMac.platforms['macos-x86_64'].available, true);
	assert.equal(zipOnlyMac.platforms['macos-x86_64'].primary.file, 'DeskMate-v1.19.0-macos-x86_64.zip');
	assert.equal(zipOnlyMac.platforms['macos-x86_64'].primary.format, 'ZIP');
	assert.deepEqual(zipOnlyMac.platforms['macos-x86_64'].extras, []);
	assert.equal(zipOnlyMac.platforms['macos-x86_64'].unavailableReason, undefined);
	assertNoBrokenUrls(zipOnlyMac);

	// Case 9: Empty release.assets + empty manifest.artifacts never emits `${downloadBase}/` or empty file
	const emptyRelease = buildReleasePayload({
		release: { tag_name: 'v2.3.0', assets: [] },
		manifest: { version: '2.3.0', release_url: 'https://github.com/SupremacySakura/desk-mate/releases/download/v2.3.0', artifacts: {} },
		sidecars: new Map(),
		fallback,
	});
	for (const key of ['macos-arm64', 'macos-x86_64', 'windows-x64', 'android', 'harmonyos']) {
		assert.equal(emptyRelease.platforms[key].available, false);
		assert.equal(emptyRelease.platforms[key].primary, null);
		assert.deepEqual(emptyRelease.platforms[key].extras, []);
	}
	assertNoBrokenUrls(emptyRelease);

	// Case 10: Checked-in release.json and release-fallback.json contain zero broken URLs
	const checkedInRelease = loadJsonIfExists(outPath);
	assert.ok(checkedInRelease, 'release.json must exist');
	assertNoBrokenUrls(checkedInRelease);
	assertNoBrokenUrls(fallback);

	// Case 11: Same-version macOS arm64 ZIP-only release must never borrow DMG primary's SHA-256
	const macArmDmgSha = '1'.repeat(64);
	const macArmZipSha = '2'.repeat(64);
	const macArmZipFile = `DeskMate-${fallback.tag}-macos-arm64.zip`;
	const macArmDmgFile = `DeskMate-${fallback.tag}-macos-arm64.dmg`;
	const macArmRelease = {
		tag_name: fallback.tag,
		assets: [
			{
				name: macArmZipFile,
				browser_download_url: `https://github.com/SupremacySakura/desk-mate/releases/download/${fallback.tag}/${macArmZipFile}`,
				size: 6100000,
			},
		],
	};
	const macArmManifest = {
		version: fallback.version,
		published_at: fallback.publishedAt,
		release_url: fallback.downloadBase,
		artifacts: {},
	};

	// Case 11A: fallback has only DMG in primary -> ZIP sha256 MUST be null
	const macFallbackDmgOnly = structuredClone(fallback);
	macFallbackDmgOnly.platforms['macos-arm64'].primary = {
		file: macArmDmgFile,
		url: `https://github.com/SupremacySakura/desk-mate/releases/download/${fallback.tag}/${macArmDmgFile}`,
		size: 6200000,
		sha256: macArmDmgSha,
		format: 'DMG',
		directMirrors: [],
	};
	macFallbackDmgOnly.platforms['macos-arm64'].extras = [];
	const macZipOnlyNoFallbackMatch = buildReleasePayload({
		release: macArmRelease,
		manifest: macArmManifest,
		sidecars: new Map(),
		fallback: macFallbackDmgOnly,
	});
	assert.equal(macZipOnlyNoFallbackMatch.platforms['macos-arm64'].available, true);
	assert.equal(macZipOnlyNoFallbackMatch.platforms['macos-arm64'].primary.file, macArmZipFile);
	assert.equal(macZipOnlyNoFallbackMatch.platforms['macos-arm64'].primary.format, 'ZIP');
	assert.equal(macZipOnlyNoFallbackMatch.platforms['macos-arm64'].primary.sha256, null);
	assertNoBrokenUrls(macZipOnlyNoFallbackMatch);

	// Case 11B: fallback has DMG in primary and ZIP in extras -> ZIP gets its exact SHA-256 from extras
	const macFallbackWithExtraZip = structuredClone(macFallbackDmgOnly);
	macFallbackWithExtraZip.platforms['macos-arm64'].extras = [
		{
			file: macArmZipFile,
			url: `https://github.com/SupremacySakura/desk-mate/releases/download/${fallback.tag}/${macArmZipFile}`,
			size: 6100000,
			sha256: macArmZipSha,
			format: 'ZIP（应用内自动更新包）',
			directMirrors: [],
		},
	];
	const macZipOnlyWithExtraMatch = buildReleasePayload({
		release: macArmRelease,
		manifest: macArmManifest,
		sidecars: new Map(),
		fallback: macFallbackWithExtraZip,
	});
	assert.equal(macZipOnlyWithExtraMatch.platforms['macos-arm64'].available, true);
	assert.equal(macZipOnlyWithExtraMatch.platforms['macos-arm64'].primary.file, macArmZipFile);
	assert.equal(macZipOnlyWithExtraMatch.platforms['macos-arm64'].primary.sha256, macArmZipSha);
	assertNoBrokenUrls(macZipOnlyWithExtraMatch);

	// Case 12: Same-version Windows x64 ZIP-only release must never borrow Setup EXE primary's SHA-256
	const winSetupSha = '3'.repeat(64);
	const winZipSha = '4'.repeat(64);
	const winSetupFile = `DeskMate-${fallback.tag}-windows-x64-setup.exe`;
	const winZipFile = `DeskMate-${fallback.tag}-windows-x64.zip`;
	const winZipOnlyRelease = {
		tag_name: fallback.tag,
		assets: [
			{
				name: winZipFile,
				browser_download_url: `https://github.com/SupremacySakura/desk-mate/releases/download/${fallback.tag}/${winZipFile}`,
				size: 18700000,
			},
		],
	};
	const winEmptyManifest = {
		version: fallback.version,
		published_at: fallback.publishedAt,
		release_url: fallback.downloadBase,
		artifacts: {},
	};

	// Case 12A: fallback has only Setup EXE in primary -> ZIP sha256 MUST be null
	const winFallbackSetupOnly = structuredClone(fallback);
	winFallbackSetupOnly.platforms['windows-x64'].primary = {
		file: winSetupFile,
		url: `https://github.com/SupremacySakura/desk-mate/releases/download/${fallback.tag}/${winSetupFile}`,
		size: 18500000,
		sha256: winSetupSha,
		format: 'EXE',
		directMirrors: [],
	};
	winFallbackSetupOnly.platforms['windows-x64'].extras = [];
	const winZipOnlyNoFallbackMatch = buildReleasePayload({
		release: winZipOnlyRelease,
		manifest: winEmptyManifest,
		sidecars: new Map(),
		fallback: winFallbackSetupOnly,
	});
	assert.equal(winZipOnlyNoFallbackMatch.platforms['windows-x64'].available, true);
	assert.equal(winZipOnlyNoFallbackMatch.platforms['windows-x64'].primary.file, winZipFile);
	assert.equal(winZipOnlyNoFallbackMatch.platforms['windows-x64'].primary.format, 'ZIP');
	assert.equal(winZipOnlyNoFallbackMatch.platforms['windows-x64'].primary.sha256, null);
	assertNoBrokenUrls(winZipOnlyNoFallbackMatch);

	// Case 12B: fallback has Setup EXE in primary and ZIP in extras -> ZIP gets its exact SHA-256 from extras
	const winFallbackWithExtraZip = structuredClone(winFallbackSetupOnly);
	winFallbackWithExtraZip.platforms['windows-x64'].extras = [
		{
			file: winZipFile,
			url: `https://github.com/SupremacySakura/desk-mate/releases/download/${fallback.tag}/${winZipFile}`,
			size: 18700000,
			sha256: winZipSha,
			format: 'ZIP',
			badge: '绿色便携版',
			directMirrors: [],
		},
	];
	const winZipOnlyWithExtraMatch = buildReleasePayload({
		release: winZipOnlyRelease,
		manifest: winEmptyManifest,
		sidecars: new Map(),
		fallback: winFallbackWithExtraZip,
	});
	assert.equal(winZipOnlyWithExtraMatch.platforms['windows-x64'].available, true);
	assert.equal(winZipOnlyWithExtraMatch.platforms['windows-x64'].primary.file, winZipFile);
	assert.equal(winZipOnlyWithExtraMatch.platforms['windows-x64'].primary.sha256, winZipSha);
	assertNoBrokenUrls(winZipOnlyWithExtraMatch);

	// Case 13: Non-matching manifest entry URL must not leak sha256 or signature to another filename
	const winMismatchedManifest = buildReleasePayload({
		release: winZipOnlyRelease,
		manifest: {
			...winEmptyManifest,
			artifacts: {
				'windows-x64': {
					url: `http://insecure.example.com/${winZipFile}`,
					sha256: '5'.repeat(64),
					signature: 'wrong-sig',
					size: 999,
				},
			},
		},
		sidecars: new Map(),
		fallback: winFallbackSetupOnly,
	});
	assert.equal(winMismatchedManifest.platforms['windows-x64'].available, true);
	assert.equal(winMismatchedManifest.platforms['windows-x64'].primary.file, winZipFile);
	assert.equal(winMismatchedManifest.platforms['windows-x64'].primary.sha256, null);
	assert.equal(winMismatchedManifest.platforms['windows-x64'].primary.signature, undefined);
	assertNoBrokenUrls(winMismatchedManifest);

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
