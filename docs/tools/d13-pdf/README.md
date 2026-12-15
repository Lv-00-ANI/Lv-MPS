# d13-pdf — D13 工程说明书 PDF 渲染

将 `docs/design/D13-engineering-design.md` 渲染为 `docs/design/D13-engineering-design.pdf`。
实现：markdown-it 转 HTML → 分页模板（`template.html`）→ headless Chrome 打印 A4 PDF。
待审提案块（`PENDING REVIEW`）会在渲染前自动剥离；**待审内容不得进入 PDF**。

## 前置

- Node.js + npm（模块 `markdown-it`，见 `package.json`）；
- Chrome 或 Chromium；不在默认路径时设置 `CHROME_PATH`。

## 使用

```sh
cd docs/tools/d13-pdf
npm ci --ignore-scripts
node render.cjs ../../design/D13-engineering-design.md ../../design/D13-engineering-design.pdf
```

调试时加 `--html <path>` 可保留生成的 HTML：

```sh
node render.cjs ../../design/D13-engineering-design.md /tmp/D13.pdf --html /tmp/D13.html
```

脚本会检查 Markdown 头部版本与 `template.html` 封面版本一致；版本变化时需同步更新模板的封面/页脚/标题、正文页脚本与目录标题，再重建。

## 重建后校验

- `pdfinfo`：页数、标题；
- 目录页链接数为章节数 + 附录数 + 参考文献（当前 24）；
- 全文无替换字符 U+FFFD；无空白/溢出页（模板脚本的调试标题可显示 `bad`/`errors`，或检查生成 HTML 的 `#layout-debug`）；
- 不含 `PENDING`/待审提案文本；封面版本、章节数、要求数与生效 D13 一致。

校验示例（需要 `pypdf`）：

```python
from pypdf import PdfReader
p = PdfReader("../../design/D13-engineering-design.pdf")
t = [(x.extract_text() or "") for x in p.pages]
print(len(t), len(p.pages[1].get("/Annots", [])), sum(x.count(chr(65533)) for x in t))
```

说明：此工具只负责 D13；SDG-001 的渲染不在本目录范围。不得手改已生成的 PDF。
