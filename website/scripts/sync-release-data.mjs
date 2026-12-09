#!/usr/bin/env node
/**
 * 从 GitHub Releases 拉取最新 `update-manifest.json`，生成 `src/data/release.json`。
 *
 * - 永远 best-effort：网络不可用、API 限流或字段缺失时，使用已提交的
 *   `src/data/release-fallback.json`（v1.17.0 真实产物、大小与 SHA-256）。
 * - 不会因为任何原因让构建失败（exit code 恒为 0）。
 * - DMG 的 SHA-256 不在 update-manifest 中（manifest 只覆盖自动更新用的 ZIP），
 *   因此额外尝试下载同 Release 的 `*.dmg.sha256` 附件补全；补全失败则沿用 fallback。
 */
import { readFileSync, writeFileSync, existsSync, mkdirSync } from 'node:fs';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const websiteRoot = resolve(here, '..');
const dataDir = join(websiteRoot, 'src/data');
const fallbackPath = join(dataDir, 'release-fallback.json');
const outPath = join(dataDir, 'release.json');

const REPO = process.env.DESKMATE_REPO || 'SupremacySakura/desk-mate';
const TOKEN = process.env.GITHUB_TOKEN || process.env.GH_TOKEN || '';

const log = (msg) => console.log(`[sync-release] ${msg}`);
const warn = (msg) => console.warn(`[sync-release] WARN ${msg}`);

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

function parseShaSidecar(text) {
	const first = String(text).trim().split(/\s+/)[0];
	return /^[0-9a-f]{64}$/i.test(first) ? first.toLowerCase() : null;
}

function fileNameFromUrl(url) {
	try {
		return decodeURIComponent(new URL(url).pathname.split('/').pop() || '');
	} catch {
		return '';
	}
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
	const downloadBase = manifest.release_url || `https://github.com/${REPO}/releases/download/${tag}`;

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

	const assetByName = new Map(assets.map((a) => [a.name, a]));

	function resolveAsset(fileName, manifestEntry) {
		const asset = assetByName.get(fileName);
		const url = asset?.browser_download_url || `${downloadBase}/${fileName}`;
		const sha256 =
			sidecars.get(fileName) ||
			manifestEntry?.sha256 ||
			fallback.platforms[manifestKeyFor(fileName)]?.primary?.sha256 ||
			null;
		return {
			file: fileName,
			url,
			size: asset?.size ?? manifestEntry?.size ?? 0,
			sha256,
			format: fileName.endsWith('.dmg') ? 'DMG' : fileName.endsWith('.zip') ? 'ZIP' : fileName.endsWith('.apk') ? 'APK' : fileName.endsWith('.hap') ? 'HAP（未签名）' : '文件',
			...(manifestEntry?.signature ? { signature: manifestEntry.signature } : {}),
		};
	}

	function manifestKeyFor(fileName) {
		if (fileName.includes('macos-arm64')) return 'macos-arm64';
		if (fileName.includes('macos-x86_64')) return 'macos-x86_64';
		if (fileName.includes('windows-x64')) return 'windows-x64';
		if (fileName.endsWith('.apk')) return 'android';
		if (fileName.endsWith('.hap')) return 'harmonyos';
		return 'macos-arm64';
	}

	const artifacts = manifest.artifacts || {};
	const platforms = structuredClone(fallback.platforms);

	// macOS：DMG 为主，ZIP 作为自动更新包补充。
	for (const key of ['macos-arm64', 'macos-x86_64']) {
		const zipName = fileNameFromUrl(artifacts[key]?.url || '');
		const dmgName = zipName.replace(/\.zip$/, '.dmg');
		const p = platforms[key];
		p.primary = resolveAsset(dmgName, null);
		if (p.primary.sha256 === null) p.primary.sha256 = fallback.platforms[key].primary.sha256;
		p.extras = zipName ? [resolveAsset(zipName, artifacts[key])] : [];
	}

	platforms['windows-x64'].primary = resolveAsset(fileNameFromUrl(artifacts['windows-x64']?.url || ''), artifacts['windows-x64']);
	platforms.android.primary = resolveAsset(fileNameFromUrl(artifacts.android?.url || ''), artifacts.android);
	platforms.harmonyos.primary = resolveAsset(fileNameFromUrl(artifacts.harmonyos?.url || ''), artifacts.harmonyos);

	return {
		schema: 1,
		source: 'github-release',
		version: manifest.version || tag.replace(/^v/, ''),
		tag,
		publishedAt: manifest.published_at || release.published_at || fallback.publishedAt,
		releaseUrl: release.html_url || `https://github.com/${REPO}/releases/tag/${tag}`,
		downloadBase,
		notes: manifest.notes || fallback.notes,
		highlights: fallback.highlights,
		platforms,
	};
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
