// 文件服务页面的静态片段：客户端脚本与页面骨架。
// 视觉基座（贴纸风格 CSS）在 portal_style_assets.h。
// 所有片段都经 html_append 的 %s 参数拼进页面，不会碰到格式化占位符。
#pragma once

namespace file_service_ui {

// 客户端脚本：目录导航、列表渲染、上传（逐个顺序发）、新建/删除/重命名、下载。
// DOM 一律用 textContent 组装，杜绝文件名注入。
inline constexpr char kFileScript[] = R"PORTALJS(
var cur='/';
function $(id){return document.getElementById(id);}
function enc(s){return encodeURIComponent(s);}
function fmtSize(n){
  if(n<1024){return n+' B';}
  if(n<1048576){return (n/1024).toFixed(1)+' KB';}
  if(n<1073741824){return (n/1048576).toFixed(1)+' MB';}
  return (n/1073741824).toFixed(2)+' GB';
}
function setStatus(t,cls){
  var s=$('status');
  s.textContent=t;
  s.className='status'+(cls?' '+cls:'');
}
function badgeSvg(dir){
  var NS='http://www.w3.org/2000/svg';
  var svg=document.createElementNS(NS,'svg');
  svg.setAttribute('viewBox','0 0 24 24');
  var p=document.createElementNS(NS,'path');
  if(dir){
    p.setAttribute('d','M20 20a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.9a2 2 0 0 1-1.69-.9L9.6 3.9A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13a2 2 0 0 0 2 2Z');
  }else{
    p.setAttribute('d','M15 2H6a2 2 0 0 0-2 2v16a2 2 0 0 0 2 2h12a2 2 0 0 0 2-2V7Z');
    var l=document.createElementNS(NS,'path');
    l.setAttribute('d','M14 2v4a2 2 0 0 0 2 2h4');
    svg.appendChild(l);
  }
  svg.appendChild(p);
  return svg;
}
function crumbs(){
  var box=$('crumb');
  while(box.firstChild){box.removeChild(box.firstChild);}
  var parts=cur.split('/').filter(function(x){return x;});
  function crumb(label,path,isLast){
    if(isLast){
      var b=document.createElement('b');
      b.textContent=label;
      b.style.color='var(--ink)';
      box.appendChild(b);
      return;
    }
    var a=document.createElement('a');
    a.textContent=label;
    a.href='javascript:void(0)';
    a.onclick=function(){navTo(path);};
    box.appendChild(a);
  }
  crumb('根目录','/',parts.length===0);
  var acc='';
  for(var i=0;i<parts.length;i++){
    acc+='/'+parts[i];
    var sp=document.createElement('span');
    sp.textContent=' / ';
    box.appendChild(sp);
    crumb(parts[i],acc,i===parts.length-1);
  }
}
function rowItem(e){
  var row=document.createElement('div');
  row.className='frow';
  var b=document.createElement('span');
  b.className='badge';
  b.appendChild(badgeSvg(e.d===1));
  row.appendChild(b);
  var fi=document.createElement('div');
  fi.className='fi';
  var name=document.createElement('b');
  name.textContent=e.n;
  fi.appendChild(name);
  var meta=document.createElement('span');
  meta.textContent=e.d===1?'文件夹':fmtSize(e.s);
  fi.appendChild(meta);
  row.appendChild(fi);
  var ops=document.createElement('div');
  ops.className='ops';
  if(e.d!==1){
    var dl=document.createElement('button');
    dl.type='button';dl.className='mini';dl.textContent='下载';
    dl.onclick=function(){window.location='/download?path='+enc(cur+'/'+e.n);};
    ops.appendChild(dl);
  }
  var rn=document.createElement('button');
  rn.type='button';rn.className='mini';rn.textContent='改名';
  rn.onclick=function(){
    var nn=prompt('新名称',e.n);
    if(!nn||nn===e.n){return;}
    post('/api/rename?path='+enc(cur+'/'+e.n)+'&name='+enc(nn),'已重命名');
  };
  ops.appendChild(rn);
  var del=document.createElement('button');
  del.type='button';del.className='mini danger';del.textContent='删除';
  del.onclick=function(){
    if(!confirm('确认删除 '+(e.d===1?'文件夹 '+e.n+' 及其全部内容':'文件 '+e.n)+' ?')){return;}
    post('/api/delete?path='+enc(cur+'/'+e.n),'已删除');
  };
  ops.appendChild(del);
  row.appendChild(ops);
  if(e.d===1){
    var open=function(){navTo(cur==='/'?cur+e.n:cur+'/'+e.n);};
    name.style.cursor='pointer';
    name.onclick=open;
    b.style.cursor='pointer';
    b.onclick=open;
  }
  return row;
}
function render(list){
  var box=$('flist');
  while(box.firstChild){box.removeChild(box.firstChild);}
  list.sort(function(a,b){
    if(a.d!==b.d){return b.d-a.d;}
    return a.n.localeCompare(b.n,'zh-CN');
  });
  if(list.length===0){
    var m=document.createElement('div');
    m.className='muted';
    m.textContent='这个文件夹是空的';
    box.appendChild(m);
    return;
  }
  for(var i=0;i<list.length;i++){box.appendChild(rowItem(list[i]));}
}
function load(){
  crumbs();
  setStatus('加载中…');
  fetch('/api/list?path='+enc(cur),{cache:'no-store'})
    .then(function(r){return r.json().then(function(j){return {ok:r.ok,j:j};});})
    .then(function(a){
      if(!a.ok){setStatus((a.j&&a.j.error)||'加载失败','err');return;}
      render(a.j.entries||[]);
      setStatus('共 '+(a.j.entries||[]).length+' 项','ok');
    })
    .catch(function(){setStatus('加载失败，请重试','err');});
}
function navTo(p){
  cur=p;
  if(cur!=='/'&&cur.charAt(cur.length-1)==='/'){cur=cur.slice(0,-1);}
  load();
}
function post(url,okText){
  setStatus('处理中…');
  fetch(url,{method:'POST'})
    .then(function(r){return r.text().then(function(t){return {ok:r.status===200,t:t};});})
    .then(function(a){
      if(a.ok){setStatus(okText,'ok');load();}
      else{setStatus(a.t||'操作失败','err');}
    })
    .catch(function(){setStatus('操作失败，请重试','err');});
}
function mkdir_(){
  var n=prompt('新文件夹名称');
  if(!n){return;}
  post('/api/mkdir?path='+enc(cur)+'&name='+enc(n),'文件夹已创建');
}
function setBar(pct){
  var fill=$('barin');
  if(pct<0){$('bar').style.display='none';fill.style.width='0%';return;}
  $('bar').style.display='block';
  fill.style.width=pct+'%';
}
function upload(){
  var input=$('upfile');
  if(!input.files||!input.files.length){setStatus('请先选择文件');return;}
  var files=input.files,total=files.length;
  // fetch 拿不到上传方向的进度，用 XHR 的 upload.onprogress 才能显示
  // 百分比和速度。多文件保持顺序发送。
  function finish(){
    input.value='';setBar(-1);setStatus('全部上传完成','ok');load();
  }
  function fail(t){
    input.value='';setBar(-1);setStatus(t,'err');
  }
  function next(i){
    if(i>=total){finish();return;}
    var f=files[i];
    var xhr=new XMLHttpRequest();
    var start=Date.now();
    setStatus('上传 '+f.name+'（'+(i+1)+'/'+total+'）…');
    setBar(0);
    xhr.open('POST','/api/upload?path='+enc(cur)+'&name='+enc(f.name));
    xhr.upload.onprogress=function(ev){
      if(!ev.lengthComputable){return;}
      var pct=Math.floor(ev.loaded*100/ev.total);
      var secs=(Date.now()-start)/1000;
      var spd=secs>0.5?fmtSize(Math.round(ev.loaded/secs))+'/s':'…';
      setStatus('上传 '+f.name+'（'+(i+1)+'/'+total+'）'+pct+'% '+spd);
      setBar(pct);
    };
    xhr.onload=function(){
      if(xhr.status===200){next(i+1);}
      else{fail(xhr.responseText||'上传失败');}
    };
    xhr.onerror=function(){fail('上传失败，请重试');};
    xhr.send(f);
  }
  next(0);
}
// ---------- 字体转换（浏览器栅格化 TTF/OTF 为 FPX1 字库并上传 /font） ----------
// 字形范围与 tools/gen_sd_font.py 保持一致，另加 ASCII 0x20-0x7E，
// 这样换大字号后中英文大小一致（固件优先用字库自带的半角字形）。
var RANGES=[[32,126],[160,255],[8192,8303],[12288,12351],[19968,40959],[65280,65519]];
var ttfFile=null;
function setFStatus(t,cls){
  var s=$('fstatus');
  s.textContent=t;
  s.className='status'+(cls?' '+cls:'');
}
function setFBar(pct){
  var fill=$('fbarin');
  if(pct<0){$('fbar').style.display='none';fill.style.width='0%';return;}
  $('fbar').style.display='block';
  fill.style.width=pct+'%';
}
function fontPicked(){
  var f=$('ttf').files[0];
  ttfFile=f||null;
  setFStatus(f?f.name+' 已选择，挑字号后点转换':'');
}
function pxChoices(){
  var out=[];
  var box=document.querySelectorAll('#pxrow input');
  for(var i=0;i<box.length;i++){if(box[i].checked){out.push(parseInt(box[i].value,10));}}
  return out;
}
function uploadBlob(blob,name,onp){
  return new Promise(function(res,rej){
    var xhr=new XMLHttpRequest();
    xhr.open('POST','/api/upload?path='+enc('/font')+'&name='+enc(name));
    xhr.upload.onprogress=function(ev){
      if(ev.lengthComputable&&onp){onp(ev.loaded*100/ev.total);}
    };
    xhr.onload=function(){xhr.status===200?res():rej(xhr.responseText||'上传失败');};
    xhr.onerror=function(){rej('上传失败，请重试');};
    xhr.send(blob);
  });
}
// 逐字画到 canvas 上采样成 1bpp 点阵，按 FPX1 布局打包成 Uint8Array。
async function buildFpx(file,px,prog){
  var buf=await file.arrayBuffer();
  var ff=new FontFace('cvtf',buf);
  await ff.load();
  document.fonts.add(ff);
  try{
    // 部分浏览器 ff.load() 之后 canvas 仍不立即启用新字体，再显式触发一次
    try{await document.fonts.load(px+'px cvtf','中A国9');}catch(e){}
    var cps=[];
    for(var r=0;r<RANGES.length;r++){
      for(var c=RANGES[r][0];c<=RANGES[r][1];c++){cps.push(c);}
    }
    var S=px*3+16,pad=8,baseline=px+8;
    var cv=document.createElement('canvas');
    cv.width=cv.height=S;
    var ctx=cv.getContext('2d',{willReadFrequently:true});
    ctx.font=px+'px cvtf';
    ctx.textBaseline='alphabetic';
    ctx.textAlign='left';
    // 试画两个字：都画不出来说明字体没被 canvas 应用，后面全空没意义
    function probeDraw(ch){
      ctx.clearRect(0,0,S,S);
      ctx.fillText(ch,pad,baseline);
      var d=ctx.getImageData(0,0,S,S).data;
      // 透明画布上黑字只有 alpha 通道有值（R 恒为 0），必须看 d[i+3]
      for(var i=0;i<d.length;i+=4){if(d[i+3]>127){return true;}}
      return false;
    }
    if(!probeDraw('国')&&!probeDraw('A')){
      throw '浏览器没能应用这个字体，试试换个 .ttf 文件';
    }
    var ascent=Math.round(px*0.75),lineH=px-1;
    var entries=[],chunks=[],blobLen=0;
    for(var i=0;i<cps.length;i++){
      // 每 64 字让出主线程，页面不卡死，进度条也能动
      if((i&63)===0){prog(i/cps.length);await new Promise(function(k){setTimeout(k,0);});}
      ctx.clearRect(0,0,S,S);
      ctx.fillText(String.fromCodePoint(cps[i]),pad,baseline);
      var dw=Math.round(ctx.measureText(String.fromCodePoint(cps[i])).width);
      var img=ctx.getImageData(0,0,S,S).data;
      var x0=S,y0=S,x1=-1,y1=-1;
      for(var y=0;y<S;y++){
        var row=y*S*4;
        for(var x=0;x<S;x++){
          if(img[row+x*4+3]>127){
            if(x<x0){x0=x;} if(x>x1){x1=x;}
            if(y<y0){y0=y;} if(y>y1){y1=y;}
          }
        }
      }
      if(x1<0){continue;}   // 字体里没有这个字，跳过
      var w=x1-x0+1,h=y1-y0+1,rb=(w+7)>>3;
      var g=new Uint8Array(rb*h);
      for(var yy=0;yy<h;yy++){
        for(var xx=0;xx<w;xx++){
          if(img[((y0+yy)*S+x0+xx)*4+3]>127){g[yy*rb+(xx>>3)]|=128>>(xx&7);}
        }
      }
      chunks.push(g);
      entries.push([cps[i],blobLen,w,h,(x0-pad)&255,(y0-baseline+ascent)&255,(dw>0?dw:px)&255]);
      blobLen+=rb*h;
    }
    if(entries.length===0){
      throw '一个字形都没采到，这个文件里没有可用的文字图形';
    }
    if(entries.length<200){
      throw '有效字形只有 '+entries.length+' 个，这个文件多半不是正文中文字体';
    }
    var idxLen=entries.length*11;
    var out=new Uint8Array(16+idxLen+blobLen);
    out.set([70,80,88,49],0);   // FPX1
    var dv=new DataView(out.buffer);
    dv.setUint16(4,entries.length,true);
    dv.setUint16(6,px,true);
    dv.setUint16(8,lineH,true);
    dv.setUint16(10,ascent,true);
    dv.setUint32(12,blobLen,true);
    var off=16;
    for(var e=0;e<entries.length;e++){
      var en=entries[e];
      dv.setUint16(off,en[0],true);
      dv.setUint32(off+2,en[1],true);
      out[off+6]=en[2];out[off+7]=en[3];out[off+8]=en[4];out[off+9]=en[5];out[off+10]=en[6];
      off+=11;
    }
    var pos=16+idxLen;
    for(var k=0;k<chunks.length;k++){out.set(chunks[k],pos);pos+=chunks[k].length;}
    document.fonts.delete(ff);
    return out;
  }catch(err){
    document.fonts.delete(ff);
    throw err;
  }
}
async function convertFont(){
  if(!ttfFile){setFStatus('先选择 .ttf 或 .otf 字体文件','err');return;}
  if(ttfFile.size<8192){
    setFStatus('这个文件只有 '+fmtSize(ttfFile.size)+'，太小了，多半不是完整字体','err');
    return;
  }
  var sizes=pxChoices();
  if(!sizes.length){setFStatus('至少勾选一个字号','err');return;}
  var base=ttfFile.name.replace(/\.[^.]+$/,'').replace(/[\\/:*?"<>|]/g,'_')||'font';
  setFStatus('准备 /font 目录…');
  // 已存在时返回 409，忽略即可
  try{await fetch('/api/mkdir?path='+enc('/')+'&name=font',{method:'POST'});}catch(e){}
  for(var s=0;s<sizes.length;s++){
    var px=sizes[s];
    try{
      setFStatus('转换 '+px+'px 字形（约两万个，等几秒）…');setFBar(0);
      var data=await buildFpx(ttfFile,px,function(p){setFBar(p*100);});
      var blob=new Blob([data],{type:'application/octet-stream'});
      setFBar(0);
      await uploadBlob(blob,base+'_'+px+'px.bin',function(pct){
        setFBar(pct);
        setFStatus('上传 '+base+'_'+px+'px.bin '+Math.floor(pct)+'%');
      });
    }catch(err){
      setFBar(-1);
      setFStatus(typeof err==='string'?err:'转换失败，换个字体文件试试','err');
      return;
    }
  }
  setFBar(-1);
  setFStatus('已把 '+sizes.length+' 个字库上传到 /font，设备阅读页「字体」页签可选','ok');
  ttfFile=null;$('ttf').value='';
  load();
}
)PORTALJS";

inline constexpr char kFileBodyHtml[] = R"PORTALHTML(
<style>
.bar{height:16px;margin-top:8px;border:var(--bw) solid var(--line);background:var(--paper);display:none;border-radius:var(--r-sm)}.bar i{display:block;height:100%;width:0;background:var(--mint);transition:width .2s}
.pxopt{display:flex;gap:6px;flex-wrap:wrap;margin-top:8px}.pxopt label{display:inline-flex;align-items:center;gap:5px;border:var(--bw) solid var(--line);background:var(--paper);border-radius:var(--r-sm);padding:4px 9px;font-weight:700;font-size:13px;cursor:pointer;user-select:none}.pxopt input{accent-color:var(--mint);width:15px;height:15px}
</style>
<main class='shell'>
  <header class='hdr'>
    <span class='badge'><svg viewBox='0 0 24 24'><line x1='22' y1='12' x2='2' y2='12'/><path d='M5.45 5.11 2 12v6a2 2 0 0 0 2 2h16a2 2 0 0 0 2-2v-6l-3.45-6.89A2 2 0 0 0 16.76 4H7.24a2 2 0 0 0-1.79 1.11z'/><line x1='6' y1='16' x2='6.01' y2='16'/><line x1='10' y1='16' x2='10.01' y2='16'/></svg></span>
    <div class='hdr-copy'><h1>TF 卡文件服务</h1><p>新建文件夹、上传、下载、改名与删除</p></div>
    <div class='hdr-r'>连接状态<b>运行中</b></div>
  </header>
  <div class='card tint-lemon'>
    <div class='sec'>
      <span class='badge'><svg viewBox='0 0 24 24'><path d='M20 20a2 2 0 0 0 2-2V8a2 2 0 0 0-2-2h-7.9a2 2 0 0 1-1.69-.9L9.6 3.9A2 2 0 0 0 7.93 3H4a2 2 0 0 0-2 2v13a2 2 0 0 0 2 2Z'/></svg></span>
      <div class='sec-copy'><h2>操作</h2><p>上传为顺序发送，请勿中途关闭页面</p></div>
    </div>
    <div class='btn-row'>
      <button type='button' class='primary' onclick='mkdir_()'>新建文件夹</button>
      <button type='button' onclick="$('upfile').click()">上传文件</button>
      <button type='button' onclick='load()'>刷新</button>
      <input id='upfile' type='file' multiple style='display:none' onchange='upload()'>
    </div>
    <p id='status' class='status'></p>
    <div id='bar' class='bar'><i id='barin'></i></div>
  </div>
  <div class='card tint-sky'>
    <div class='sec'>
      <span class='badge' style='background:var(--lemon)'><svg viewBox='0 0 24 24' fill='none' stroke='currentColor' stroke-width='2' stroke-linecap='round' stroke-linejoin='round'><polyline points='4 7 4 4 20 4 20 7'/><line x1='9' y1='20' x2='15' y2='20'/><line x1='12' y1='4' x2='12' y2='20'/></svg></span>
      <div class='sec-copy'><h2>字体转换</h2><p>TTF/OTF 转成阅读字库，自动上传到 /font</p></div>
    </div>
    <div class='btn-row'>
      <button type='button' onclick="$('ttf').click()">选择字体文件</button>
      <button type='button' class='primary' onclick='convertFont()'>转换并上传</button>
      <input id='ttf' type='file' accept='.ttf,.otf' style='display:none' onchange='fontPicked()'>
    </div>
    <div id='pxrow' class='pxopt'>
      <label><input type='checkbox' value='12'>12px</label>
      <label><input type='checkbox' value='14'>14px</label>
      <label><input type='checkbox' value='16' checked>16px</label>
      <label><input type='checkbox' value='18'>18px</label>
      <label><input type='checkbox' value='20'>20px</label>
      <label><input type='checkbox' value='24'>24px</label>
    </div>
    <p id='fstatus' class='status'></p>
    <div id='fbar' class='bar'><i id='fbarin'></i></div>
  </div>
  <div class='card'>
    <div class='sec'>
      <span class='badge' style='background:var(--sky)'><svg viewBox='0 0 24 24'><path d='M22 19a2 2 0 0 1-2 2H4a2 2 0 0 1-2-2V5a2 2 0 0 1 2-2h5l2 3h9a2 2 0 0 1 2 2z'/></svg></span>
      <div class='sec-copy'><h2>文件列表</h2><p>点文件名进入文件夹，支持中文</p></div>
    </div>
    <div id='crumb' class='crumb'></div>
    <div id='flist' class='flist'></div>
  </div>
  <div class='foot'>
    设备与手机需在同一 Wi-Fi 下。删除文件夹会连同里面内容一起删除；单个文件不超过 16MB。转换出的字库在设备「阅读 → 弹层 → 字体」里选用。
  </div>
</main>
)PORTALHTML";

} // namespace file_service_ui
