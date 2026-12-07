// Optional documentation build. Install its Node packages in the output directory.
import fs from 'node:fs';
import path from 'node:path';
import { createRequire } from 'node:module';
import { createHash } from 'node:crypto';
import { fileURLToPath, pathToFileURL } from 'node:url';

const docs = path.dirname(fileURLToPath(import.meta.url));
const root = path.dirname(docs);
const out = path.resolve(process.argv[2] ?? path.join(root, 'build/guide'));
fs.mkdirSync(out, { recursive: true });
const require = createRequire(path.join(out, 'guide.cjs'));
const { marked } = await import(pathToFileURL(require.resolve('marked')).href);
const { chromium } = require('playwright');
const mermaid = path.join(path.dirname(require.resolve('mermaid')), 'mermaid.min.js');
const stem = 'TaskflowLite-Guide.zh-CN';
const source = fs.readFileSync(path.join(docs, stem + '.md'), 'utf8').replaceAll('\r\n', '\n');
const digest = createHash('sha256').update(source).digest('hex');
const escape = text => text.replaceAll('&', '&amp;').replaceAll('<', '&lt;').replaceAll('>', '&gt;').replaceAll('"', '&quot;');
const titles = {
    overview: '任务提交、调度与完成', deps: '异步依赖与结果读取',
    async_lifetime: '动态依赖的引用生命周期', coroutine_routes: '协程操作与恢复路径',
    join: '子任务完成与父协程恢复', coro_handshake: '外部操作的挂起与恢复交接',
    frame_storage: '协程帧的分配路径'
};
const headings = [];
let headingIndex = 0;
let diagramCount = 0;
marked.use({ renderer: {
    code({ text, lang }) {
        if (lang !== 'mermaid') return false;
        diagramCount++;
        const id = text.match(/diagram-id:\s*(\w+)/)?.[1];
        const caption = titles[id] ? '<figcaption>' + titles[id] + '</figcaption>' : '';
        return '<figure class="diagram"><pre class="mermaid">' + escape(text) + '</pre>' + caption + '</figure>\n';
    },
    heading({ tokens, depth }) {
        const inner = this.parser.parseInline(tokens);
        if (++headingIndex === 1) return ''; // The cover contains the document title.
        const id = 'section-' + headingIndex;
        const major = depth === 1 && /^\d/.test(inner);
        if (major || /^附录 [AB]/.test(inner)) headings.push({ id, title: inner });
        return '<h' + depth + ' id="' + id + '"' + (major ? ' class="chapter"' : '') + '>' +
            inner + '</h' + depth + '>\n';
    }
}});
let body = marked.parse(source).replace('class="part-anchor"', 'class="part-anchor first-part"');
body = body.replace(/<pre>(<code\b[^>]*>[\s\S]*?<\/code>)<\/pre>/g, (all, code) =>
    code.split('\n').length <= 17 ? '<pre class="short-code">' + code + '</pre>' : all);
body = body.replace(/<table>([\s\S]*?)<\/table>/g, (all, content) =>
    (content.match(/<tr>/g) || []).length <= 9 ? '<table class="short-table">' + content + '</table>' : all);
body = body.replace(/href="([^"]+)"/g, (all, href) => {
    if (/^(?:[a-z][\w+.-]*:|#|\/\/)/i.test(href)) return all;
    const relative = path.relative(root, path.resolve(docs, href)).split(path.sep).join('/');
    return 'href="https://github.com/wicyn/taskflowlite/blob/main/' + relative + '"';
});
const toc = headings.map(({ id, title }) => '<li><a href="#' + id + '">' + title + '</a></li>').join('');
const css = [
  '@page { size:A4; margin:19mm 16mm 18mm; }',
  '*{box-sizing:border-box;}',
  'html{font-family:"Microsoft YaHei","Noto Sans SC",sans-serif;color:#24384b;font-size:9.3pt;line-height:1.58;}',
  'body{margin:0;} a{color:#225d95;text-decoration:none;}',
  'p{margin:2.3mm 0;orphans:3;widows:3;}',
  'h1,h2,h3,h4{color:#173653;line-height:1.35;break-after:avoid;page-break-after:avoid;}',
  'h1{font-size:21pt;margin:0 0 5mm;padding-bottom:3mm;border-bottom:1.3pt solid #cedde9;}',
  'h1.chapter{break-before:auto;margin-top:7mm;}',
  'h2{font-size:13pt;margin:6mm 0 2.7mm;} h3{font-size:11pt;margin:4.3mm 0 2mm;}',
  'h4{font-size:10pt;margin:4mm 0 2mm;} strong{font-weight:700;}',
  'ul,ol{padding-left:5.5mm;margin:2.5mm 0;} li{margin:1mm 0;} li>p{margin:0.8mm 0;}',
  'blockquote{margin:4mm 0;padding:2.5mm 4mm;background:#eff5fa;border-left:2.5pt solid #5d8aae;color:#3d5870;}',
  'blockquote p{margin:1.2mm 0;}',
  'code{font-family:Consolas,"Microsoft YaHei",monospace;font-size:0.92em;background:#f0f4f7;padding:0.15mm 0.7mm;overflow-wrap:anywhere;}',
  'pre{font-family:Consolas,"Microsoft YaHei",monospace;font-size:8.2pt;line-height:1.5;background:#f3f6f9;border:0.5pt solid #d9e2ea;border-left:2pt solid #89a9c3;border-radius:3px;padding:3mm 3.5mm;margin:3.5mm 0;white-space:pre-wrap;overflow-wrap:anywhere;tab-size:4;orphans:3;widows:3;}',
  'pre code{font:inherit;background:none;padding:0;white-space:inherit;}',
  'pre.short-code{break-inside:avoid;}',
  'table{border-collapse:collapse;table-layout:fixed;width:100%;font-size:8.4pt;line-height:1.48;margin:3.5mm 0;}',
  'thead{display:table-header-group;} tr{break-inside:avoid;} th,td{border:0.5pt solid #d2dee7;padding:2.1mm 2.5mm;text-align:left;vertical-align:top;overflow-wrap:anywhere;}',
  'th{background:#e9f1f8;color:#244966;font-weight:700;} tbody tr:nth-child(even){background:#f8fafc;}',
  'td code,th code{padding:0;font-size:0.96em;background:none;}',
  'hr{display:none;} .mermaid{background:transparent;border:none;padding:0;margin:0;white-space:normal;}',
  '.part-anchor{break-after:avoid;margin:8mm 0 5mm;padding:3mm 3.5mm;background:#eaf1f8;color:#315c80;font-size:10pt;font-weight:700;border-left:3pt solid #537ea0;}',
  '.part-anchor.first-part{break-before:page;margin-top:0;}',
  '.part-anchor+h1.chapter{break-before:avoid;margin-top:0;}',
  '.guide-kicker{margin:3mm 0;padding:3mm 4mm;border:0.5pt solid #d7e3ec;border-radius:4px;background:#f7fafc;}',
  'figure.diagram{margin:4mm 0;break-inside:avoid;padding:3mm;border:0.5pt solid #e0e7ee;border-radius:4px;}',
  '.diagram svg{width:100%;height:auto;max-height:91mm;object-fit:contain;display:block;}',
  'figcaption{text-align:center;font-size:8pt;color:#61798d;margin-top:2mm;}',
  '.cover{height:245mm;break-after:page;position:relative;padding:23mm 7mm 0;border-top:3mm solid #244f75;}',
  '.cover .eyebrow{font:9pt Consolas,monospace;letter-spacing:1.7px;color:#537592;}',
  '.cover h1{border:0;font:700 38pt Arial,sans-serif;margin:17mm 0 0;color:#193f61;padding:0;}',
  '.cover h2{font-size:27pt;margin:3mm 0 10mm;color:#2a5b7e;}',
  '.cover .sub{font-size:12pt;line-height:2;color:#547087;}',
  '.cover .rule{height:1mm;width:28mm;background:#4b8a9b;margin:14mm 0 8mm;}',
  '.cover .meta{font-size:10pt;line-height:2.1;color:#466177;}',
  '.cover .bottom{position:absolute;bottom:8mm;font:9pt Consolas,monospace;letter-spacing:1px;color:#7590a5;}',
  '.toc{break-after:page;} .toc h1{font-size:23pt;} .toc p{font-size:9pt;color:#61758a;}',
  '.toc ol{list-style:none;padding:0;columns:2;column-gap:10mm;font-size:8.3pt;line-height:1.55;}',
  '.toc li{margin:0 0 2.0mm;break-inside:avoid;} .toc a{color:#304d67;}',
  '.compact-table,table.short-table{break-inside:avoid;} .compact-table table{font-size:8.5pt;}'
].join('\n');
const cover = '<section class="cover"><div class="eyebrow">C++20 / HEADER-ONLY / TASK GRAPHS</div><h1>TaskflowLite</h1><h2>完整使用手册</h2><div class="sub">任务图 · 异步执行 · 动态运行时<br>协作等待 · 协程恢复 · 调度与生命周期</div><div class="rule"></div><div class="meta">公开接口与执行契约<br>31 组实战场景 · 42 个仓库示例<br>依据本仓库源码、测试与示例整理</div><div class="bottom">WICYN / TASKFLOWLITE</div></section>';
const html = '<!doctype html><html lang="zh-CN"><head><meta charset="utf-8"><title>TaskflowLite 完整使用手册</title><style>' + css + '</style></head><body>' + cover + '<section class="toc"><h1>目录 / Contents</h1><p>点击章节标题可跳转。细分小节可通过 PDF 书签或搜索定位。</p><ol>' + toc + '</ol></section><main>' + body + '</main></body></html>';
const htmlPath = path.join(out, 'guide.html');
fs.writeFileSync(htmlPath, html, 'utf8');
const browser = await chromium.launch({ executablePath: process.env.CHROMIUM_PATH || undefined });
try {
    const page = await browser.newPage();
    await page.goto(pathToFileURL(htmlPath).href);
    await page.addScriptTag({ path: mermaid });
    await page.emulateMedia({ media: 'print' });
    const stats = await page.evaluate(async () => {
        await document.fonts.ready;
        window.mermaid.initialize({ startOnLoad: false, securityLevel: 'strict', theme: 'neutral',
            flowchart: { htmlLabels: false }, sequence: { useMaxWidth: true } });
        await window.mermaid.run({ querySelector: '.mermaid' });
        return {
            diagrams: document.querySelectorAll('figure.diagram svg').length,
            tables: document.querySelectorAll('main table').length,
            codeBlocks: document.querySelectorAll('main pre code').length,
            horizontalOverflow: [...document.querySelectorAll('pre,table,td,th')]
                .filter(el => el.scrollWidth > el.clientWidth + 2).length
        };
    });
    if (stats.diagrams !== diagramCount || stats.horizontalOverflow) throw new Error(JSON.stringify(stats));
    const pdf = await page.pdf({
        format: 'A4', preferCSSPageSize: true, printBackground: true, displayHeaderFooter: true,
        headerTemplate: '<div style="font:8px Arial;color:#8194a5;margin-left:60px">TASKFLOWLITE / USER GUIDE</div>',
        footerTemplate: '<div style="font:8px Arial;color:#8194a5;width:100%;margin:0 60px;text-align:right"><span class="pageNumber"></span> / <span class="totalPages"></span></div>',
        tagged: true, outline: true
    });
    // All objects and the cross-reference table precede this standard PDF comment.
    const footer = pdf.lastIndexOf('\nstartxref');
    if (footer < 0) throw new Error('Missing PDF cross-reference footer');
    const marker = Buffer.from('\n% TaskflowLite-Markdown-SHA256 ' + digest);
    const pdfPath = path.join(out, stem + '.pdf');
    fs.writeFileSync(pdfPath, Buffer.concat([pdf.subarray(0, footer), marker, pdf.subarray(footer)]));
    console.log(JSON.stringify({ ...stats, pdf: pdfPath }));
} finally {
    await browser.close();
}
