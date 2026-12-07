#!/usr/bin/env node
/**
 * 同步 DeskMate 站点所需的品牌与图标资产（幂等、可在 CI 中重复执行）。
 *
 * 1. 从 `shared/icons/svg/*.svg` 抽取 Quiet Glyph 的 inner markup，生成
 *    `src/components/icons/glyphs.json`（只含 path 数据，仍使用 currentColor）。
 * 2. 从 `apps/macos-host/Resources/AppIcon.icns` 导出真实应用图标 PNG / favicon。
 * 3. 生成 Open Graph 社交卡片（SVG 源 + PNG 渲染）。
 * 4. 把 `docs/assets/screenshot-host-ui.png` 优化复制到 `src/assets/`。
 *
 * 任何一步失败都只降级为警告：站点仍然可以用已提交的资产构建，
 * 绝不会因为缺少 macOS 专有工具（iconutil / sips）而在 CI 上失败。
 */
import { execFileSync } from 'node:child_process';
import { existsSync, mkdirSync, mkdtempSync, readFileSync, readdirSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { dirname, join, resolve } from 'node:path';
import { fileURLToPath } from 'node:url';

const here = dirname(fileURLToPath(import.meta.url));
const websiteRoot = resolve(here, '..');
const repoRoot = resolve(websiteRoot, '..');

const paths = {
	glyphSrc: join(repoRoot, 'shared/icons/svg'),
	glyphOut: join(websiteRoot, 'src/components/icons/glyphs.json'),
	icns: join(repoRoot, 'apps/macos-host/Resources/AppIcon.icns'),
	publicDir: join(websiteRoot, 'public'),
	screenshotSrc: join(repoRoot, 'docs/assets/screenshot-host-ui.png'),
	screenshotOut: join(websiteRoot, 'src/assets/screenshot-host-ui.png'),
	ogSvg: join(websiteRoot, 'public/og-card.svg'),
	ogPng: join(websiteRoot, 'public/og-card.png'),
};

const log = (msg) => console.log(`[sync-assets] ${msg}`);
const warn = (msg) => console.warn(`[sync-assets] WARN ${msg}`);

function run(cmd, args) {
	return execFileSync(cmd, args, { stdio: ['ignore', 'pipe', 'pipe'], encoding: 'utf8' });
}

function tryRun(cmd, args) {
	try {
		return { ok: true, out: run(cmd, args) };
	} catch (error) {
		return { ok: false, error };
	}
}

/* ------------------------------------------------------------------ */
/* 1. Quiet Glyph -> glyphs.json                                       */
/* ------------------------------------------------------------------ */

function syncGlyphs() {
	if (!existsSync(paths.glyphSrc)) {
		warn(`未找到 ${paths.glyphSrc}，保留已提交的 glyphs.json`);
		return;
	}
	const files = readdirSync(paths.glyphSrc).filter((f) => f.endsWith('.svg')).sort();
	const glyphs = {};
	for (const file of files) {
		const name = file.replace(/\.svg$/, '');
		const raw = readFileSync(join(paths.glyphSrc, file), 'utf8');
		const inner = raw
			.replace(/<\?xml[\s\S]*?\?>/g, '')
			.replace(/<!--[\s\S]*?-->/g, '')
			.replace(/<svg[^>]*>/i, '')
			.replace(/<\/svg>\s*$/i, '')
			.replace(/\n\s*\n/g, '\n')
			.trim();
		glyphs[name] = inner;
	}
	mkdirSync(dirname(paths.glyphOut), { recursive: true });
	writeFileSync(paths.glyphOut, `${JSON.stringify(glyphs, null, '\t')}\n`, 'utf8');
	log(`glyphs.json 已同步（${files.length} 个 Quiet Glyph）`);
}

/* ------------------------------------------------------------------ */
/* 2. App icon -> PNG / favicon                                        */
/* ------------------------------------------------------------------ */

function exportAppIcon() {
	if (!existsSync(paths.icns)) {
		warn(`未找到 ${paths.icns}，跳过应用图标导出`);
		return;
	}
	mkdirSync(paths.publicDir, { recursive: true });

	// 优先用 iconutil 拆出全部尺寸；不可用时退回 sips 直接缩放。
	const workDir = mkdtempSync(join(tmpdir(), 'deskmate-icns-'));
	let exported = false;
	const iconutil = tryRun('iconutil', ['-c', 'iconset', '-o', join(workDir, 'AppIcon.iconset'), paths.icns]);
	if (iconutil.ok && existsSync(join(workDir, 'AppIcon.iconset'))) {
		// 统一从最大尺寸（1024px）向下缩放，避免 iconset 文件名与目标尺寸错位。
		const master = join(workDir, 'AppIcon.iconset', 'icon_512x512@2x.png');
		const source = existsSync(master)
			? master
			: join(workDir, 'AppIcon.iconset', 'icon_512x512.png');
		if (existsSync(source)) {
			const targets = [
				['apple-touch-icon.png', 1024],
				['icon-512.png', 512],
				['icon-256.png', 256],
				['icon-128.png', 128],
				['icon-64.png', 64],
				['icon-32.png', 32],
			];
			for (const [outName, size] of targets) {
				const res = tryRun('sips', [
					'-s', 'format', 'png',
					'-z', String(size), String(size),
					source,
					'--out', join(paths.publicDir, outName),
				]);
				if (!res.ok) warn(`sips 导出 ${outName} 失败`);
			}
			exported = true;
		}
	}
	if (!exported) {
		const fallback = tryRun('sips', ['-s', 'format', 'png', paths.icns, '--out', join(paths.publicDir, 'icon-512.png'), '-Z', '512']);
		if (fallback.ok) {
			for (const [outName, size] of [
				['apple-touch-icon.png', 1024],
				['icon-256.png', 256],
				['icon-128.png', 128],
				['icon-64.png', 64],
				['icon-32.png', 32],
			]) {
				tryRun('sips', ['-z', String(size), String(size), join(paths.publicDir, 'icon-512.png'), '--out', join(paths.publicDir, outName)]);
			}
			exported = true;
		}
	}
	rmSync(workDir, { recursive: true, force: true });
	if (!exported) {
		warn('iconutil / sips 均不可用，保留已提交的图标资产');
		return;
	}
	// favicon.ico：直接复用 64px PNG（现代浏览器与 GitHub Pages 均支持 PNG favicon）。
	const fav = join(paths.publicDir, 'icon-64.png');
	if (existsSync(fav)) {
		writeFileSync(join(paths.publicDir, 'favicon.ico'), readFileSync(fav));
	}
	log('应用图标 PNG / favicon 已导出');
}

/* ------------------------------------------------------------------ */
/* 3. Open Graph card                                                  */
/* ------------------------------------------------------------------ */

const OG_SVG = `<svg xmlns="http://www.w3.org/2000/svg" width="1200" height="630" viewBox="0 0 1200 630" role="img" aria-label="桌伴副屏 DeskMate">
  <defs>
    <linearGradient id="bg" x1="0" y1="0" x2="1" y2="1">
      <stop offset="0%" stop-color="#141518"/>
      <stop offset="55%" stop-color="#1B1D23"/>
      <stop offset="100%" stop-color="#23252B"/>
    </linearGradient>
    <linearGradient id="accent" x1="0" y1="0" x2="1" y2="0">
      <stop offset="0%" stop-color="#2E7BFF"/>
      <stop offset="100%" stop-color="#3D82FF"/>
    </linearGradient>
  </defs>
  <rect width="1200" height="630" fill="url(#bg)"/>
  <g opacity="0.5">
    <circle cx="1060" cy="96" r="220" fill="none" stroke="#2E313A" stroke-width="1.5"/>
    <circle cx="1060" cy="96" r="150" fill="none" stroke="#2E313A" stroke-width="1.5"/>
  </g>
  <g transform="translate(88 96)">
    <rect x="0" y="0" width="96" height="96" rx="26" fill="#23252B" stroke="#2E313A" stroke-width="1.5"/>
    <g transform="translate(24 24) scale(2)" fill="none" stroke="#F4F4F6" stroke-width="1.5" stroke-linecap="round" stroke-linejoin="round">
      <rect x="3" y="4.5" width="18" height="13" rx="2.5"/>
      <path d="M12 17.5v3"/>
      <path d="M9 20.5h6"/>
    </g>
  </g>
  <text x="88" y="272" font-family="-apple-system, 'PingFang SC', 'Hiragino Sans GB', 'Microsoft YaHei', sans-serif" font-size="76" font-weight="700" fill="#F4F4F6">桌伴副屏 DeskMate</text>
  <text x="88" y="344" font-family="-apple-system, 'PingFang SC', 'Hiragino Sans GB', 'Microsoft YaHei', sans-serif" font-size="34" font-weight="500" fill="#A3A6B1">一根 USB-C 线 · 把鸿蒙 / Android 平板变成 120Hz 独立扩展副屏</text>
  <g transform="translate(88 402)">
    <rect x="0" y="0" width="424" height="64" rx="18" fill="#1D2B45" stroke="#2D4775" stroke-width="1.5"/>
    <text x="28" y="41" font-family="ui-monospace, 'SF Mono', Menlo, monospace" font-size="24" font-weight="600" fill="#3D82FF">120 FPS · HEVC · USB AOA</text>
  </g>
  <g transform="translate(536 402)">
    <rect x="0" y="0" width="336" height="64" rx="18" fill="#162B23" stroke="#234A3B" stroke-width="1.5"/>
    <text x="28" y="41" font-family="ui-monospace, 'SF Mono', Menlo, monospace" font-size="24" font-weight="600" fill="#36CF8E">零网络权限 · 本地链路</text>
  </g>
  <rect x="88" y="528" width="1024" height="3" rx="1.5" fill="url(#accent)"/>
  <text x="88" y="578" font-family="ui-monospace, 'SF Mono', Menlo, monospace" font-size="24" fill="#727580">macOS · Windows  ⇄  HarmonyOS NEXT · Android</text>
</svg>
`;

async function writeOgCard() {
	mkdirSync(paths.publicDir, { recursive: true });
	writeFileSync(paths.ogSvg, OG_SVG, 'utf8');
	log('og-card.svg 已写入');

	/*
	 * 只在 macOS 上重新渲染 og-card.png。
	 *
	 * OG 卡片里的中文依赖 macOS 自带字体（PingFang SC / Hiragino Sans GB）。
	 * Ubuntu CI runner 虽然随 Astro 装上了 sharp，却没有这些字体，
	 * `sharp(Buffer.from(OG_SVG))` 会把中文渲染成缺字方框（tofu），
	 * 并覆盖仓库里已经渲染好的清晰 `public/og-card.png`。
	 * 因此非 macOS 环境一律跳过渲染，保留已提交的 PNG。
	 * 需要在别的宿主上强制重渲时传 `--force-og`。
	 */
	const forceOg = process.argv.includes('--force-og');
	if (!forceOg && process.platform !== 'darwin' && existsSync(paths.ogPng)) {
		log(`非 macOS 环境（${process.platform}）且 og-card.png 已存在，跳过 PNG 渲染，保留已提交版本`);
		return;
	}

	// 尝试用 sharp 渲染（仓库已随 Astro 依赖安装）；失败则保留 SVG 兜底。
	// 只有当渲染结果与已提交文件不一致时才覆盖，避免产生无意义的 git 噪音。
	try {
		const sharpModule = join(websiteRoot, 'node_modules/sharp');
		if (!existsSync(sharpModule)) {
			warn('未安装 sharp，保留 og-card.svg 作为社交卡片');
			return;
		}
		const { default: sharp } = await import('sharp');
		const buffer = await sharp(Buffer.from(OG_SVG, 'utf8')).png({ compressionLevel: 9 }).toBuffer();
		if (existsSync(paths.ogPng) && readFileSync(paths.ogPng).equals(buffer)) {
			log('og-card.png 已是最新，跳过渲染');
			return;
		}
		writeFileSync(paths.ogPng, buffer);
		log('og-card.png 已渲染');
	} catch (error) {
		warn(`og-card.png 渲染失败，保留 SVG：${error instanceof Error ? error.message : error}`);
	}
}

/* ------------------------------------------------------------------ */
/* 4. Host UI screenshot                                               */
/* ------------------------------------------------------------------ */

async function syncScreenshot() {
	if (!existsSync(paths.screenshotSrc)) {
		warn(`未找到 ${paths.screenshotSrc}，保留已提交的截图`);
		return;
	}
	mkdirSync(dirname(paths.screenshotOut), { recursive: true });
	try {
		const { default: sharp } = await import('sharp');
		await sharp(paths.screenshotSrc)
			.resize({ width: 1800, withoutEnlargement: true })
			.png({ compressionLevel: 9, quality: 90 })
			.toFile(paths.screenshotOut);
		log('screenshot-host-ui.png 已优化复制');
	} catch (error) {
		const res = tryRun('sips', ['-Z', '1800', paths.screenshotSrc, '--out', paths.screenshotOut]);
		if (!res.ok) {
			warn(`截图复制失败：${error instanceof Error ? error.message : error}`);
		} else {
			log('screenshot-host-ui.png 已通过 sips 复制');
		}
	}
}

syncGlyphs();
exportAppIcon();
await writeOgCard();
await syncScreenshot();
log('完成');
