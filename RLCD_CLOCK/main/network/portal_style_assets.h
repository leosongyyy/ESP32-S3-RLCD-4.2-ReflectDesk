// 配网页与文件服务页共用的「贴纸玩具」视觉系统。
// 参考 HueLeaf 本地控制台（FrameFilm / ForFilm 风格）：
// 奶油底 + 点阵纹理、3px 硬边描边、偏移实心投影、圆形图标徽章、糖果色卡片、
// 按钮悬停上浮 / 按下位移。两个页面的语义类名也统一走这一套。
//
// 注意：CSS 里含有 '%'（radial-gradient、字号等），所有引用点必须把它当作
// html_append 的 %s 参数传入，不能当作格式化串本身。
#pragma once

namespace portal_style {

inline constexpr char kStickerCss[] = R"PORTALCSS(
:root{
  color-scheme:light;
  --cream:#FFF8E7;--cream-2:#FFFDF6;--paper:#FFFFFF;--field:#FFFBF0;
  --ink:#12100E;--dim:#5B544A;--faint:#8B8375;
  --line:#12100E;--bw:3px;
  --lemon:#D8F14A;--coral:#FF6B5A;--sky:#4FB3FF;--mint:#3ED6A8;--sun:#FFD84D;
  --accent:#276BA8;--ok:#1F8A5B;--err:#C0392B;
  --r-xs:12px;--r-sm:16px;--r:20px;
  --sh-1:3px 3px 0 var(--line);--sh-2:5px 5px 0 var(--line);
  --fd:ui-rounded,"SF Pro Rounded","PingFang SC","Microsoft YaHei",system-ui,sans-serif;
  --fb:"PingFang SC","Hiragino Sans GB","Microsoft YaHei",system-ui,sans-serif;
  --fm:ui-monospace,SFMono-Regular,Menlo,Consolas,monospace;
}
*{box-sizing:border-box}
html{background:var(--cream)}
body{
  margin:0;background-color:var(--cream);color:var(--ink);
  font-size:15px;line-height:1.55;font-family:var(--fb);
  background-image:radial-gradient(var(--cream-2) 22%,transparent 23%);
  background-size:22px 22px;background-attachment:fixed;
  -webkit-font-smoothing:antialiased;
}
button,input{font:inherit}
button{-webkit-tap-highlight-color:transparent}
.shell{width:min(100%,560px);margin:0 auto;padding:16px 14px 48px}
.hdr{display:flex;align-items:center;gap:12px;margin:4px 2px 16px}
.badge{
  width:46px;height:46px;flex:0 0 auto;display:grid;place-items:center;
  background:var(--lemon);border:var(--bw) solid var(--line);
  border-radius:50%;box-shadow:var(--sh-1);
}
.badge svg{width:24px;height:24px;fill:none;stroke:#12100E;stroke-width:2.2;stroke-linecap:round;stroke-linejoin:round}
.hdr-copy{min-width:0}
.hdr-copy h1{margin:0;font-family:var(--fd);font-size:1.3rem;font-weight:800;letter-spacing:.2px}
.hdr-copy p{margin:3px 0 0;font-size:.78rem;color:var(--dim);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.hdr-r{margin-left:auto;text-align:right;font-size:.74rem;color:var(--dim);flex:0 1 150px;min-width:0}
.hdr-r b{display:block;max-width:150px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font-family:var(--fd);font-size:.84rem;color:var(--ink)}
.card{
  position:relative;background:var(--paper);border:var(--bw) solid var(--line);
  border-radius:var(--r);box-shadow:var(--sh-2);padding:16px 16px 18px;margin-bottom:16px;
}
.card.tint-lemon{background:var(--lemon)}
.card.tint-coral{background:var(--coral)}
.card.tint-sky{background:var(--sky)}
.card.tint-mint{background:var(--mint)}
.card.tint-sun{background:var(--sun)}
.card.tint-lemon,.card.tint-coral,.card.tint-sky,.card.tint-mint,.card.tint-sun{color:var(--ink)}
.sec{display:flex;align-items:center;gap:10px;margin:0 0 12px}
.sec .badge{width:38px;height:38px;box-shadow:2px 2px 0 var(--line)}
.sec .badge svg{width:19px;height:19px}
.sec-copy{min-width:0}
.sec-copy h2{margin:0;font-family:var(--fd);font-size:1.05rem;font-weight:800}
.sec-copy p{margin:2px 0 0;font-size:.74rem;color:var(--dim);white-space:nowrap;overflow:hidden;text-overflow:ellipsis}
.card.tint-lemon .sec-copy p,.card.tint-coral .sec-copy p,
.card.tint-sky .sec-copy p,.card.tint-mint .sec-copy p,
.card.tint-sun .sec-copy p{color:var(--ink);opacity:.72}
.fld{margin-top:11px}
.fld:first-of-type{margin-top:0}
label{display:block;margin:0 0 5px;color:var(--dim);font-size:.84rem;font-weight:600}
label em{font-size:.76rem;font-style:normal;color:var(--faint);font-weight:500}
input{
  width:100%;height:44px;border:2px solid var(--line);border-radius:var(--r-xs);
  padding:0 12px;background:var(--field);color:var(--ink);outline:none;font-size:16px;
}
input::placeholder{color:var(--faint)}
input:focus{background:#fff;box-shadow:var(--sh-1)}
input:disabled{color:var(--faint);opacity:.6;cursor:not-allowed}
button{
  font-family:var(--fd);font-weight:600;font-size:.88rem;cursor:pointer;
  padding:9px 14px;color:var(--ink);background:var(--paper);
  border:var(--bw) solid var(--line);border-radius:var(--r-xs);box-shadow:var(--sh-1);
  transition:transform .13s cubic-bezier(.2,1.4,.4,1),box-shadow .13s;
}
button:hover:not(:disabled){transform:translate(-2px,-2px);box-shadow:var(--sh-2)}
button:active:not(:disabled){transform:translate(2px,2px);box-shadow:0 0 0 var(--line)}
button:disabled{opacity:.45;cursor:not-allowed;transform:none;box-shadow:var(--sh-1)}
button.primary{background:var(--lemon)}
button.danger{background:var(--coral)}
button.mini{padding:5px 10px;font-size:.76rem;border-radius:10px;box-shadow:2px 2px 0 var(--line)}
.btn-row{display:flex;flex-wrap:wrap;gap:9px}
.feedback{
  margin:0 0 12px;padding:12px 14px;border:var(--bw) solid var(--line);
  border-radius:var(--r-sm);background:var(--coral);box-shadow:var(--sh-1);
  font-size:.86rem;line-height:1.5;color:var(--ink);
}
.feedback strong{display:block;margin-bottom:3px;font-size:.95rem;font-family:var(--fd)}
.feedback.err{background:var(--coral)}
.feedback.ok,.feedback.success{background:var(--mint)}
.feedback.pending{background:var(--sky)}
.save-status{
  display:none;margin:11px 0 0;padding:11px 13px;border:2px solid var(--line);
  border-radius:var(--r-sm);background:var(--paper);box-shadow:var(--sh-1);
  color:var(--ink);font-size:.84rem;
}
.save-status.show{display:flex;align-items:center;gap:9px}
.status{margin:10px 0 0;font-size:.82rem;color:var(--dim);min-height:1.2em;word-break:break-all}
.status.ok{color:var(--ok)}
.status.err{color:var(--err)}
.dot{
  display:inline-block;width:9px;height:9px;border-radius:50%;background:currentColor;
  margin-right:7px;animation:pulse 1.1s ease-in-out infinite;
}
@keyframes pulse{50%{opacity:.35;transform:scale(.7)}}
.wifi-list{display:grid;grid-template-columns:1fr;gap:8px}
.wifi{
  width:100%;min-height:44px;border:2px solid var(--line);border-radius:var(--r-xs);
  padding:8px 12px;display:flex;align-items:center;justify-content:space-between;gap:8px;
  background:var(--field);color:var(--ink);text-align:left;
  box-shadow:2px 2px 0 var(--line);font-family:var(--fb);
}
.wifi span{min-width:0;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;font-size:.9rem}
.wifi b{flex:0 0 auto;color:var(--dim);font-size:.72rem;white-space:nowrap;font-family:var(--fm)}
.wifi:hover:not(:disabled){background:#fff;transform:translate(-1px,-1px);box-shadow:3px 3px 0 var(--line)}
.wifi:active:not(:disabled){transform:translate(1px,1px);box-shadow:0 0 0 var(--line)}
.muted{
  padding:12px;border:2px dashed var(--faint);border-radius:var(--r-xs);
  color:var(--dim);background:transparent;font-size:.84rem;
}
.flag{
  display:inline-block;font-size:.72rem;padding:2px 10px;border:2px solid var(--line);
  border-radius:999px;background:var(--paper);color:var(--dim);
  font-family:var(--fd);font-weight:600;white-space:nowrap;
}
.flag.ok{border-color:var(--ok);color:var(--ok)}
.flag.err{border-color:var(--err);color:var(--err)}
.foot{border-top:2.5px dashed var(--line);margin-top:18px;padding-top:12px;font-size:.74rem;color:var(--dim);line-height:1.6;overflow-wrap:anywhere}
.flist{display:grid;grid-template-columns:1fr;gap:8px}
.frow{
  display:flex;align-items:center;gap:10px;border:2px solid var(--line);
  border-radius:var(--r-xs);background:var(--field);padding:8px 10px;
  box-shadow:2px 2px 0 var(--line);min-width:0;
}
.frow .badge{width:34px;height:34px;border-width:2px;box-shadow:none}
.frow .badge svg{width:16px;height:16px}
.frow .fi{min-width:0;flex:1 1 auto}
.frow .fi b{display:block;font-size:.88rem;word-break:break-all;line-height:1.35}
.frow .fi span{font-size:.68rem;color:var(--dim);font-family:var(--fm)}
.frow .ops{display:flex;gap:6px;flex:0 0 auto;flex-wrap:wrap;justify-content:flex-end}
.crumb{
  display:flex;flex-wrap:wrap;align-items:center;gap:4px;
  font-size:.82rem;color:var(--dim);margin:0 0 12px;font-family:var(--fm);word-break:break-all;
}
.crumb a{color:var(--accent);text-decoration:none;border-bottom:1px dashed currentColor}
.linkbtn{
  display:flex;justify-content:center;align-items:center;margin-top:14px;
  font-family:var(--fd);font-weight:600;font-size:.9rem;color:var(--ink);
  background:var(--lemon);border:var(--bw) solid var(--line);border-radius:var(--r-xs);
  box-shadow:var(--sh-1);text-decoration:none;min-height:46px;
}
.meta{
  padding-top:12px;border-top:2px dashed var(--line);margin-top:16px;
  color:var(--dim);font-size:.8rem;line-height:1.7;word-break:break-all;
}
@media(max-width:430px){
  .shell{padding:12px 10px 36px}
  .hdr-r{flex-basis:118px}
  .hdr-r b{max-width:118px}
}
@media(prefers-reduced-motion:reduce){
  *{animation:none!important;transition:none!important}
}
)PORTALCSS";

} // namespace portal_style
