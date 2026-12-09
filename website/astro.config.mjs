// @ts-check
import { defineConfig } from 'astro/config';
import starlight from '@astrojs/starlight';

/**
 * 桌伴副屏（DeskMate）官方中文宣传站 + 在线文档门户。
 *
 * - `site` / `base` 固定为 GitHub Pages 的 `/desk-mate/` 子路径部署。
 * - Starlight 负责 `/desk-mate/docs/**` 文档门户；`src/pages/index.astro`
 *   是完全自定义的落地页（不使用 Starlight splash 模板）。
 * - Pagefind 离线全文检索由 Starlight 内置集成在构建末尾生成。
 */
export default defineConfig({
	site: 'https://supremacysakura.github.io',
	base: '/desk-mate',
	trailingSlash: 'ignore',
	build: { format: 'directory' },
	integrations: [
		starlight({
			title: '桌伴副屏',
			description:
				'桌伴副屏（DeskMate）：一根 USB-C 线，把鸿蒙 / Android 平板与手机变成 macOS / Windows 的 120Hz 独立扩展副屏。',
			tagline: 'USB-C AOA 有线扩展副屏 · 四端原生 · 零网络权限',
			// Starlight 0.34 用 `locales.root` 表达默认语言；保留 root locale
			// 是为了让未来新增语言时无需改动路由（`/docs/**` 保持不变）。
			locales: {
				root: { label: '简体中文', lang: 'zh-CN', dir: 'ltr' },
			},
			logo: {
				src: './src/assets/app-icon.png',
				alt: '桌伴副屏',
				replacesTitle: false,
			},
			favicon: '/favicon.ico',
			social: [{ icon: 'github', label: 'GitHub', href: 'https://github.com/SupremacySakura/desk-mate' }],
			editLink: {
				baseUrl: 'https://github.com/SupremacySakura/desk-mate/edit/main/website/',
			},
			lastUpdated: false,
			credits: false,
			tableOfContents: { minHeadingLevel: 2, maxHeadingLevel: 3 },
			pagination: true,
			pagefind: true,
			sidebar: [
				{
					label: '开始使用',
					items: [
						{ label: '快速上手', link: '/docs/getting-started/' },
						{ label: '常见问题排查', link: '/docs/guides/troubleshooting/' },
					],
				},
				{
					label: '平台指南',
					items: [
						{ label: 'macOS 主控端', link: '/docs/guides/macos/' },
						{ label: 'Windows 主控端', link: '/docs/guides/windows/' },
						{ label: 'HarmonyOS NEXT 客户端', link: '/docs/guides/harmonyos/' },
						{ label: 'Android 客户端', link: '/docs/guides/android/' },
					],
				},
				{
					label: '功能说明',
					items: [
						{ label: '显示与多屏拓扑', link: '/docs/features/display-and-topology/' },
						{ label: '反向触控、键鼠台与音频', link: '/docs/features/touch-and-audio/' },
						{ label: '数位屏与数位板', link: '/docs/features/drawing-tablet/' },
					],
				},
				{
					label: '架构与验证',
					items: [
						{ label: '四端架构与线缆协议', link: '/docs/architecture/overview/' },
						{ label: '性能验证与浸泡实测', link: '/docs/architecture/benchmarks/' },
					],
				},
				{
					label: '参考',
					items: [{ label: '开源协议与贡献', link: '/docs/reference/license-and-contributing/' }],
				},
			],
			components: {
				Header: './src/components/starlight/Header.astro',
				Sidebar: './src/components/starlight/Sidebar.astro',
				Footer: './src/components/starlight/Footer.astro',
			},
			customCss: ['./src/styles/starlight-custom.css'],
		}),
	],
});
