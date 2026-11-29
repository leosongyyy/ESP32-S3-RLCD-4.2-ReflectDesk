#!/usr/bin/env python3
"""生成 epub 测试样本 + 用标准库 html.parser 产出「预期纯文本」，供 C++ 提取结果比对。

样本覆盖：
  - 中文/英文混排、HTML 实体（&amp; &nbsp; &#x4E2D; &#20013;）
  - script/style/head 应整段丢弃
  - <img>/<svg> 图片应丢弃，不留替代文本
  - 块级标签 p/div/h1/h2/br/li 应断行分段
  - spine 指定的章节顺序（chapter2 在 zip 里排在 chapter1 前面，验证按 spine 而非 zip 顺序）
  - 相对路径 href（../Text/chapter3.xhtml）与 URL 编码空格（%20）
"""
import os
import zipfile
import html
from html.parser import HTMLParser

HERE = os.path.dirname(os.path.abspath(__file__))

CONTAINER = """<?xml version="1.0" encoding="UTF-8"?>
<container version="1.0" xmlns="urn:oasis:names:tc:opendocument:xmlns:container">
  <rootfiles>
    <rootfile full-path="OEBPS/content.opf" media-type="application/oebps-package+xml"/>
  </rootfiles>
</container>
"""

OPF = """<?xml version="1.0" encoding="UTF-8"?>
<package xmlns="http://www.idpf.org/2007/opf" version="2.0" unique-identifier="BookId">
  <metadata xmlns:dc="http://purl.org/dc/elements/1.1/">
    <dc:title>测试之书</dc:title>
    <dc:creator>无名</dc:creator>
  </metadata>
  <manifest>
    <item id="ncx" href="toc.ncx" media-type="application/x-dtbncx+xml"/>
    <item id="c1" href="Text/chapter1.xhtml" media-type="application/xhtml+xml"/>
    <item id="c2" href="Text/chapter2.xhtml" media-type="application/xhtml+xml"/>
    <item id="c3" href="Text/../Text/chapter%203.xhtml" media-type="application/xhtml+xml"/>
    <item id="img" href="Images/cover.jpg" media-type="image/jpeg"/>
    <item id="css" href="style.css" media-type="text/css"/>
  </manifest>
  <spine toc="ncx">
    <itemref idref="c1"/>
    <itemref idref="c2"/>
    <itemref idref="c3"/>
  </spine>
</package>
"""

CH1 = """<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml">
<head><title>第一章</title><style>body{color:red}</style></head>
<body>
  <h1>第一章 起风了</h1>
  <p>这是一段中文正文，包含&#x4E2D;文实体和&#20013;文数字实体。</p>
  <p>这里有英文 Hello &amp; welcome，还有&nbsp;不换行空格。 <img src="../Images/cover.jpg" alt="这是图片替代文字不应显示"/></p>
  <script>var x = "这段脚本不应显示";</script>
  <p>第二段结束前有一行。<br/>这是 br 之后的新行。</p>
</body>
</html>
"""

CH2 = """<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml">
<head><title>第二章</title></head>
<body>
  <h2>第二章 未名</h2>
  <div>div 里的文字，外面有 <b>加粗</b> 与 <i>斜体</i>。</div>
  <ul><li>列表第一项</li><li>列表第二项</li></ul>
  <svg xmlns="http://www.w3.org/2000/svg"><text>这段 svg 文字不应显示</text></svg>
  <p>末尾段落，包含 &lt;尖括号&gt; 与 &quot;引号&quot;。</p>
</body>
</html>
"""

CH3 = """<?xml version="1.0" encoding="utf-8"?>
<html xmlns="http://www.w3.org/1999/xhtml">
<body>
  <h1>第三章 终章</h1>
  <p>文件名带 %20 编码的空格，路径含 .. 规范化。</p>
  <p>&#x5C3E;&#x7AE0;&#x8BDD;&#x5B8C;。</p>
</body>
</html>
"""


class TextExtractor(HTMLParser):
    """独立参考实现：用标准库解析 XHTML，产出预期纯文本。"""

    BLOCK = {"p", "div", "h1", "h2", "h3", "h4", "h5", "h6", "li", "tr", "br", "blockquote", "pre"}
    SKIP = {"script", "style", "svg", "image", "head", "title"}

    def __init__(self):
        super().__init__(convert_charrefs=True)
        self.out = []
        self.skip_depth = 0

    def handle_starttag(self, tag, attrs):
        tag = tag.lower()
        if tag in self.SKIP:
            self.skip_depth += 1
        elif tag == "img":
            pass
        elif tag in self.BLOCK:
            self.out.append("\n")

    def handle_startendtag(self, tag, attrs):
        tag = tag.lower()
        if tag in self.SKIP or tag == "img":
            return
        if tag in self.BLOCK:
            self.out.append("\n")

    def handle_endtag(self, tag):
        tag = tag.lower()
        if tag in self.SKIP:
            if self.skip_depth > 0:
                self.skip_depth -= 1
        elif tag in self.BLOCK:
            self.out.append("\n")

    def handle_data(self, data):
        if self.skip_depth == 0:
            # 折叠连续空白为单空格，保留节点首尾原有的空白（与 C++ 实现一致）
            collapsed = " ".join(data.split())
            if not collapsed:
                if data:
                    self.out.append(" ")
                return
            if data[0].isspace():
                collapsed = " " + collapsed
            if data[-1].isspace():
                collapsed = collapsed + " "
            self.out.append(collapsed)


def extract_reference(files, order):
    """按 order（href 列表）拼接各 xhtml 的参考文本。"""
    all_text = []
    for href in order:
        raw = files[href]
        data = raw.decode("utf-8") if isinstance(raw, bytes) else raw
        p = TextExtractor()
        p.feed(data)
        text = "".join(p.out)
        # 规整：去每行首尾空格，折叠连续空行
        lines = []
        for line in text.split("\n"):
            line = line.strip()
            if line:
                lines.append(line)
        all_text.extend(lines)
    return "\n".join(all_text) + "\n"


def make():
    epub_path = os.path.join(HERE, "sample.epub")
    files = {
        "mimetype": "application/epub+zip",
        "META-INF/container.xml": CONTAINER,
        "OEBPS/content.opf": OPF,
        # 故意让 chapter2 在 zip 里排在 chapter1 之前，验证 spine 顺序
        "OEBPS/Text/chapter2.xhtml": CH2,
        "OEBPS/Text/chapter1.xhtml": CH1,
        "OEBPS/Text/chapter 3.xhtml": CH3,
        "OEBPS/Images/cover.jpg": b"\xff\xd8\xff\xe0FAKEJPEGDATA\xff\xd9",
        "OEBPS/style.css": "body { color: red; }",
    }
    with zipfile.ZipFile(epub_path, "w", zipfile.ZIP_DEFLATED) as z:
        # mimetype 必须 stored 且不压缩、排第一（epub 规范）
        zi = zipfile.ZipInfo("mimetype")
        zi.compress_type = zipfile.ZIP_STORED
        z.writestr(zi, files["mimetype"])
        for name, data in files.items():
            if name == "mimetype":
                continue
            z.writestr(name, data)

    # 参考文本，按 spine 顺序 c1 -> c2 -> c3
    order = ["OEBPS/Text/chapter1.xhtml", "OEBPS/Text/chapter2.xhtml",
             "OEBPS/Text/chapter 3.xhtml"]
    ref = extract_reference(files, order)
    ref_path = os.path.join(HERE, "sample_expected.txt")
    with open(ref_path, "w", encoding="utf-8") as f:
        f.write(ref)

    print("wrote", epub_path)
    print("wrote", ref_path)
    print("--- expected text ---")
    print(ref)


if __name__ == "__main__":
    make()
