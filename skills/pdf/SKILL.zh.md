---
name: pdf
description: 处理 PDF 文件 —— 提取文本、创建 PDF、合并文档。当用户要求读取 PDF、创建 PDF 或处理 PDF 文件时使用。
---

# PDF Processing Skill（PDF 处理技能）

你现在具备 PDF 操作能力。遵循以下工作流：

## 读取 PDF

**方式 1：快速文本提取（推荐）**
```bash
# 使用 pdftotext（poppler-utils）
pdftotext input.pdf -  # 输出到标准输出
pdftotext input.pdf output.txt  # 输出到文件

# 如果没有 pdftotext，可以试：
python3 -c "
import fitz  # PyMuPDF
doc = fitz.open('input.pdf')
for page in doc:
    print(page.get_text())
"
```

**方式 2：逐页处理并读取元数据**
```python
import fitz  # pip install pymupdf

doc = fitz.open("input.pdf")
print(f"Pages: {len(doc)}")
print(f"Metadata: {doc.metadata}")

for i, page in enumerate(doc):
    text = page.get_text()
    print(f"--- Page {i+1} ---")
    print(text)
```

## 创建 PDF

**方式 1：从 Markdown 生成（推荐）**
```bash
# 使用 pandoc
pandoc input.md -o output.pdf

# 自定义样式
pandoc input.md -o output.pdf --pdf-engine=xelatex -V geometry:margin=1in
```

**方式 2：用代码生成**
```python
from reportlab.lib.pagesizes import letter
from reportlab.pdfgen import canvas

c = canvas.Canvas("output.pdf", pagesize=letter)
c.drawString(100, 750, "Hello, PDF!")
c.save()
```

**方式 3：从 HTML 生成**
```bash
# 使用 wkhtmltopdf
wkhtmltopdf input.html output.pdf

# 或用 Python
python3 -c "
import pdfkit
pdfkit.from_file('input.html', 'output.pdf')
"
```

## 合并 PDF

```python
import fitz

result = fitz.open()
for pdf_path in ["file1.pdf", "file2.pdf", "file3.pdf"]:
    doc = fitz.open(pdf_path)
    result.insert_pdf(doc)
result.save("merged.pdf")
```

## 拆分 PDF

```python
import fitz

doc = fitz.open("input.pdf")
for i in range(len(doc)):
    single = fitz.open()
    single.insert_pdf(doc, from_page=i, to_page=i)
    single.save(f"page_{i+1}.pdf")
```

## 关键库

| 任务 | 库 | 安装 |
|------|-----|------|
| 读取/写入/合并 | PyMuPDF | `pip install pymupdf` |
| 从零创建 | ReportLab | `pip install reportlab` |
| HTML 转 PDF | pdfkit | `pip install pdfkit` + wkhtmltopdf |
| 文本提取 | pdftotext | `brew install poppler` / `apt install poppler-utils` |

## 最佳实践

1. **使用前先检查工具是否已安装**
2. **处理编码问题** —— PDF 可能包含各种字符编码
3. **大文件**：逐页处理以避免内存问题
4. **扫描版 PDF 用 OCR**：如果文本提取结果为空，说明页面只是图片，需用 `pytesseract`（Tesseract OCR 引擎的 Python 封装，需另装 `tesseract-ocr` 本体和对应语言包如 `tesseract-ocr-chi-sim`）先把页面渲染成图片再识别
