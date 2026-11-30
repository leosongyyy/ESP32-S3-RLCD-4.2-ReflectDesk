// 集中维护设备配网页与电脑调试 Demo 共用的表单结构和页面脚本。
// 视觉基座（贴纸玩具风格）在 portal_style_assets.h，两个页面共用。
// 注意 kFormHtml 会作为 html_append 的格式化串使用（带 3 个 %s），
// 里面除这 3 个占位符外不能出现任何 '%' 字符。
#pragma once

#include "portal_style_assets.h"

namespace wifi_portal_ui {

// 保留旧名字做转发，pages.cpp 与调试 Demo 的引用点不用跟着改。
inline constexpr const char *kCommonCss = portal_style::kStickerCss;

inline constexpr char kCommonScript[] = R"PORTAL(
function pick(ssid){
  var field=document.querySelector("[name=ssid]");
  if(!field){return;}
  field.value=ssid;
  var password=document.querySelector("[name=pass]");
  if(password){password.focus();}
}
function beginSave(form){
  var provider=document.getElementById("weather-provider");
  if(provider){provider.value=document.getElementById("open-meteo").checked?"open_meteo":"qweather";}
  var button=form.querySelector(".submit");
  var status=document.getElementById("save-status");
  if(button){
    button.disabled=true;
    button.textContent="正在保存，请稍候…";
  }
  if(status){status.classList.add("show");}
  setTimeout(function(){form.submit();},80);
  return false;
}
function selectWeatherProvider(){
  var toggle=document.getElementById('open-meteo');
  var selected=toggle && toggle.checked;
  var provider=document.getElementById('weather-provider');
  if(provider){provider.value=selected?'open_meteo':'qweather';}
  ['weather-key','weather-host'].forEach(function(id){var field=document.getElementById(id);if(field){field.disabled=selected;}});
}
document.addEventListener('DOMContentLoaded',selectWeatherProvider);
)PORTAL";

inline constexpr char kFormHtml[] = R"PORTAL(
<form method='post' action='/save' accept-charset='UTF-8' onsubmit='return beginSave(this)'>
  <div class='card tint-sky'>
    <div class='sec'>
      <span class='badge'><svg viewBox='0 0 24 24'><path d='M5 12.55a11 11 0 0 1 14.08 0'/><path d='M1.42 9a16 16 0 0 1 21.16 0'/><path d='M8.53 16.11a6 6 0 0 1 6.95 0'/><line x1='12' y1='20' x2='12.01' y2='20'/></svg></span>
      <div class='sec-copy'><h2>联网配置</h2><p>连接并验证后自动进入工作状态</p></div>
    </div>
    <div class='fld'>
      <label for='wifi-ssid'>主 Wi-Fi 名称（SSID）</label>
      <input id='wifi-ssid' name='ssid' placeholder='请选择或输入 Wi-Fi 名称' value='%s' autocomplete='off'>
    </div>
    <div class='fld'>
      <label for='wifi-pass'>主 Wi-Fi 密码</label>
      <input id='wifi-pass' name='pass' placeholder='请输入 Wi-Fi 密码' type='password' autocomplete='current-password'>
      <p class='hint'>SSID 未改变时，密码留空可继续使用原密码。</p>
    </div>
    <div class='fld'>
      <label for='backup-wifi-ssid'>备用 Wi-Fi 名称 <em>选填</em></label>
      <input id='backup-wifi-ssid' name='backup_ssid' placeholder='主 Wi-Fi 不可用时自动尝试' value='%s' autocomplete='off'>
    </div>
    <div class='fld'>
      <label for='backup-wifi-pass'>备用 Wi-Fi 密码 <em>选填</em></label>
      <input id='backup-wifi-pass' name='backup_pass' placeholder='请输入备用 Wi-Fi 密码' type='password' autocomplete='off'>
      <p class='hint'>可不配置；备用连接成功后会自动成为首选 Wi-Fi。</p>
    </div>
  </div>
  <div class='card tint-sun'>
    <div class='sec'>
      <span class='badge'><svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='4'/><path d='M12 2v2'/><path d='M12 20v2'/><path d='m4.93 4.93 1.41 1.41'/><path d='m17.66 17.66 1.41 1.41'/><path d='M2 12h2'/><path d='M20 12h2'/><path d='m6.34 17.66-1.41 1.41'/><path d='m19.07 4.93-1.41 1.41'/></svg></span>
      <div class='sec-copy'><h2>天气服务</h2><p>用于天气、预报与空气质量</p></div>
    </div>
    <div class='fld'>
      <label style='display:flex;align-items:center;gap:8px'><input id='open-meteo' type='checkbox' onchange='selectWeatherProvider()' style='width:18px;height:18px;padding:0;margin:0'> 使用 Open-Meteo</label>
      <input id='weather-provider' type='hidden' name='weather_provider' value='qweather'>
      <p class='hint'>开启后无需和风密钥，不提供天气预警，空气质量使用 US AQI。公共服务仅限非商业使用。</p>
      <p class='hint'>数据：<a href='https://open-meteo.com/' target='_blank' rel='noopener'>Open-Meteo</a> / <a href='https://atmosphere.copernicus.eu/' target='_blank' rel='noopener'>CAMS</a>；城市：<a href='https://www.geonames.org/' target='_blank' rel='noopener'>GeoNames</a></p>
    </div>
    <div class='fld' data-qweather>
      <label for='weather-key'>和风天气 API 密钥</label>
      <input id='weather-key' name='api_key' placeholder='请输入和风天气 API Key' value='' autocomplete='off'>
    </div>
    <div class='fld' data-qweather>
      <label for='weather-host'>和风天气 API Host</label>
      <input id='weather-host' name='api_host' placeholder='例如：abc123.re.qweatherapi.com' value='' autocomplete='off' aria-describedby='api-host-hint'>
      <p id='api-host-hint' class='hint'>请在和风天气控制台「设置 - API Host」中查看；只填写域名，不含 https:// 和路径。已有 Host 时可留空。</p>
    </div>
    <div class='fld'>
      <label for='weather-city'>天气城市 <em>选填</em></label>
      <input id='weather-city' name='weather_city' placeholder='例如：杭州；留空则根据公网 IP 自动定位' value='%s' autocomplete='off'>
    </div>
  </div>
  <div class='card tint-coral'>
    <div class='sec'>
      <span class='badge'><svg viewBox='0 0 24 24'><circle cx='12' cy='12' r='10'/><polyline points='12 6 12 12 16 14'/></svg></span>
      <div class='sec-copy'><h2>离线使用</h2><p>不连接 Wi-Fi 时设置本地时间</p></div>
    </div>
    <div class='fld'>
      <label for='manual_time'>离线日期和时间 <em>选填</em></label>
      <input id='manual_time' name='manual_time' type='datetime-local' placeholder='连接 Wi-Fi 时可留空' aria-describedby='manual-time-hint'>
      <p id='manual-time-hint' class='hint'>正常连接 Wi-Fi 时留空；仅离线使用时填写。</p>
    </div>
  </div>
  <div class='btn-row'>
    <button class='submit primary' type='submit' style='flex:1 1 100%;min-height:48px'>保存并连接</button>
  </div>
  <p id='save-status' class='save-status' role='status' aria-live='polite'><span class='dot' aria-hidden='true'></span><span>正在保存设置并连接，请稍候…</span></p>
</form>
)PORTAL";

} // namespace wifi_portal_ui
