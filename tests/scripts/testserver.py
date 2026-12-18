#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NØR Browser authors
"""Deterministic local test server for NØR Browser smoke tests.

Serves simple pages with predictable titles and a redirect. The browser's
--smoke* modes point at this server (default http://127.0.0.1:8377).

Usage: python3 tests/scripts/testserver.py [port]
"""
import json
import os
import sys
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from urllib.parse import urlparse

STYLE = """
<style>
 body { font-family: sans-serif; background: #14121a; color: #e8e4f0;
        padding: 40px; }
 a { color: #8b5cf6; }
</style>
"""


class Handler(BaseHTTPRequestHandler):
    protocol_version = "HTTP/1.1"

    # Deterministic ETags for the conditional-request (304) tests.
    # Padding keeps the body above the 512-byte plausibility threshold.
    FILTER_LIST = (
        "! Title: NOR test filter list\n"
        "! Version: 1\n"
        "||tracker.example^\n"
        "||ads.example.com^$third-party\n"
        "@@||good.example^\n"
        "test.example##.ad-banner\n"
        "##.generic-ad\n"
    ) + "".join(
        f"||padding{i}.example.net^$script\n" for i in range(120)
    )
    FILTER_LIST_ETAG = '"nor-test-list-v1"'

    def log_message(self, fmt, *args):  # quiet
        pass

    def _send(self, body: str, code: int = 200, location: str = None):
        payload = body.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "text/html; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(payload)))
        if location:
            self.send_header("Location", location)
        self.end_headers()
        self.wfile.write(payload)

    def _send_filter_list(self, body: str, etag: str):
        payload = body.encode("utf-8")
        self.send_response(200)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("ETag", etag)
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def _send_text(self, body: str, code: int = 200):
        payload = body.encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "text/plain; charset=utf-8")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)

    def do_GET(self):
        path = urlparse(self.path).path
        if path == "/hello":
            self._send(
                f"<html><head><title>NOR Smoke Hello</title>{STYLE}</head>"
                "<body><h1>It works!</h1>"
                "<p>This page was served by the local NØR test server.</p>"
                "</body></html>")
        elif path == "/links":
            self._send(
                f"<html><head><title>NOR Smoke Links</title>{STYLE}</head>"
                "<body><h1>Links</h1>"
                '<p><a id="target" href="/target">Go to target page</a></p>'
                '<p><a href="/hello">Back to hello</a></p>'
                '<p><a id="dl" href="/download" download>Download a file</a></p>'
                "</body></html>")
        elif path == "/target":
            self._send(
                f"<html><head><title>NOR Smoke Target</title>{STYLE}</head>"
                "<body><h1>Target reached</h1></body></html>")
        elif path == "/legacy-jquery":
            # Legacy-site fixture for the JavaScript console E2E mode:
            # real jQuery 3.7.1 + the two obsolete calls ($.isArray,
            # .selectmenu) that produce the console errors QA observed
            # while browsing older websites. See the file header.
            fixtures = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                   "..", "fixtures", "legacy")
            with open(os.path.join(fixtures, "legacy-jquery.html"), "rb") as f:
                payload = f.read()
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        elif path == "/assets/jquery-4.1.0.min.js":
            fixtures = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                                   "..", "fixtures", "legacy")
            with open(os.path.join(fixtures, "jquery-4.1.0.min.js"), "rb") as f:
                payload = f.read()
            self.send_response(200)
            self.send_header("Content-Type", "text/javascript; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        elif path == "/download":
            payload = b"NOR smoke download payload v1\n"
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Disposition",
                             'attachment; filename="nor-smoke-file.txt"')
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        elif path == "/redirect":
            self._send("redirecting", code=302, location="/target")
        elif path == "/blocked-tracker":
            # Pretends to be a tracker host for interceptor tests.
            self._send("<html><body>tracker</body></html>")
        elif path == "/filterlist/good":
            # Conditional GET support: answer 304 when the ETag matches.
            if self.headers.get("If-None-Match") == self.FILTER_LIST_ETAG:
                self.send_response(304)
                self.send_header("ETag", self.FILTER_LIST_ETAG)
                self.end_headers()
                return
            self._send_filter_list(self.FILTER_LIST, self.FILTER_LIST_ETAG)
        elif path == "/filterlist/corrupt":
            # Truncated binary garbage: must never replace a cached list.
            payload = bytes(range(256)) * 8
            self.send_response(200)
            self.send_header("Content-Type", "application/octet-stream")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        elif path == "/filterlist/html-error":
            # An HTML error page dressed up as a list.
            self._send_filter_list(
                "<html><head><title>503 Service Unavailable</title></head>"
                "<body><h1>503</h1></body></html>", '"error-page"')
        elif path == "/cosmetic":
            # Page with ad-like elements for cosmetic-filter tests.
            self._send(
                f"<html><head><title>NOR Smoke Cosmetic</title>{STYLE}</head>"
                "<body>"
                '<div class="ad-banner">AD BANNER VISIBLE</div>'
                '<div class="generic-ad">GENERIC AD VISIBLE</div>'
                '<div class="content">REAL CONTENT</div>'
                "</body></html>")
        elif path == "/blocking":
            # End-to-end network-blocking page. Local resources exercise the
            # interceptor + engine wiring; real tracker URLs exercise the
            # actual EasyList/EasyPrivacy rules against the live internet.
            # Every result is recorded in window.__nor by onload/onerror.
            self._send(
                "<html><head><title>NOR Smoke Blocking</title>"
                "<script>"
                "window.__nor={};"
                "function t(k){window.__nor[k]='pending';"
                "return function(e){window.__nor[k]=(e&&e.type==='load')?'load':'error';};}"
                "</script></head><body>"
                # --- controls: must ALWAYS load ---
                '<img src="/pixel.png" onload="t(\'img-local\')(event)" '
                'onerror="t(\'img-local\')(event)">'
                '<script src="/content.js" onload="t(\'script-local\')(event)" '
                'onerror="t(\'script-local\')(event)"></script>'
                # --- local rules: blocked-ad.js must be blocked ---
                '<script src="/blocked-ad.js" onload="t(\'local-blocked\')(event)" '
                'onerror="t(\'local-blocked\')(event)"></script>'
                # --- exception rule must win over the blocking rule ---
                '<script src="/allowed-exception.js" onload="t(\'local-exception\')(event)" '
                'onerror="t(\'local-exception\')(event)"></script>'
                # --- real trackers with the real EasyList/EasyPrivacy ---
                '<script src="https://securepubads.g.doubleclick.net/tag/js/gpt.js" '
                'onload="t(\'doubleclick\')(event)" onerror="t(\'doubleclick\')(event)"></script>'
                '<script src="https://www.google-analytics.com/analytics.js" '
                'onload="t(\'ganalytics\')(event)" onerror="t(\'ganalytics\')(event)"></script>'
                '<script src="https://www.googletagmanager.com/gtag/js?id=GTM-NORTEST" '
                'onload="t(\'gtm\')(event)" onerror="t(\'gtm\')(event)"></script>'
                '<script src="https://sb.scorecardresearch.com/beacon.js" '
                'onload="t(\'scorecard\')(event)" onerror="t(\'scorecard\')(event)"></script>'
                "</body></html>")
        elif path == "/pixel.png":
            # 1x1 transparent PNG.
            payload = bytes.fromhex(
                "89504e470d0a1a0a0000000d49484452000000010000000108060000001f15"
                "c4890000000d4944415478da63fcc0f0cf000301010018dd8db00000000049"
                "454e44ae426082")
            self.send_response(200)
            self.send_header("Content-Type", "image/png")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        elif path == "/content.js":
            payload = b"/* innocent content script */\n"
            self.send_response(200)
            self.send_header("Content-Type", "text/javascript")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        elif path == "/blocked-ad.js":
            payload = b"/* would-be ad */\n"
            self.send_response(200)
            self.send_header("Content-Type", "text/javascript")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        elif path == "/allowed-exception.js":
            payload = b"/* whitelisted by exception rule */\n"
            self.send_response(200)
            self.send_header("Content-Type", "text/javascript")
            self.send_header("Cache-Control", "no-store")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        elif path == "/headers":
            # Dumps the request headers the browser actually sent (as JSON)
            # so the privacy smoke test can verify DNT / Sec-GPC / UA.
            import json
            hdrs = {k.lower(): v for k, v in self.headers.items()}
            body = ("<html><head><title>NOR Smoke Headers</title></head>"
                    "<body><pre id='h'>" + json.dumps(hdrs).replace("<", "&lt;")
                    + "</pre></body></html>")
            self._send(body)
        elif path == "/fp-cookie":
            # First-party cookie round-trip: set + read document.cookie in
            # the MAIN frame. Must keep working when 3p-cookie blocking is on.
            self._send(
                "<html><head><title>NOR Smoke FirstPartyCookie</title></head>"
                "<body><script>"
                "document.cookie='norfp=1;path=/;max-age=60';"
                "window.__fp=document.cookie.indexOf('norfp=1')>=0?'ok':'missing';"
                "</script></body></html>")
        elif path == "/tp-cookie-set":
            # Embedded cross-site (http://127.0.0.1 vs first-party localhost):
            # sets a cookie with a permissive policy and reports whether it
            # survived, via postMessage to the embedding parent.
            self.send_response(200)
            self.send_header("Content-Type", "text/html; charset=utf-8")
            self.send_header("Cache-Control", "no-store")
            # SameSite=None (cross-site cookie) without Secure: Chromium
            # drops it unless the test run disables that restriction.
            self.send_header("Set-Cookie",
                             "nor3p=1; Path=/; SameSite=None; Max-Age=60")
            payload = ("<html><head><title>NOR 3P</title></head><body>"
                       "<script>"
                       "var ok = document.cookie.indexOf('nor3p=1')>=0;"
                       "try{parent.postMessage({nor3p: ok ? 'stored' : 'blocked', jar: document.cookie || '<empty>'}, '*');}"
                       "catch(e){}"
                       "</script></body></html>").encode("utf-8")
            self.send_header("Content-Length", str(len(payload)))
            self.end_headers()
            self.wfile.write(payload)
        elif path == "/privacy":
            # Parent page for the third-party-cookie check. The parent is
            # served from http://localhost:<port> while the iframe loads
            # https://127.0.0.1:<tls_port> — a different site (scheme and
            # host differ), so its cookie is third-party. The TLS origin is
            # required because modern Chromium only accepts cross-site
            # cookies (SameSite=None) from secure contexts.
            self._send(
                "<html><head><title>NOR Smoke Privacy</title>"
                "<script>window.__nor={};"
                "window.addEventListener('message',function(e){"
                "if(e.data&&('nor3p' in e.data))window.__nor.tp=e.data.nor3p;});"
                "</script></head><body>"
                '<iframe id="tp" src="https://127.0.0.1:%d/tp-cookie-set" '
                'width="10" height="10"></iframe>'
                "</body></html>" % (self.server.server_address[1] + 1))
        elif path == "/fingerprint":
            # Fingerprint-shield self-test page. Runs 250ms after load
            # (after the browser's late-apply safety net) and reports a
            # JSON object in window.__nor:
            #   canvas:   determinism + noise statistics of getImageData
            #             and of a decoded toDataURL PNG
            #   webgl:    context usable, debug-renderer extension hidden,
            #             readPixels determinism/noise, tiny-read exactness
            #   audio:    copyFromChannel factor bounds + determinism,
            #             OfflineAudioContext render determinism
            #   nav:      hardwareConcurrency/deviceMemory stability+shape
            #   fonts:    queryLocalFonts default-deny probe
            #   taint:    cross-origin image readback must still throw
            # The taint image comes from the self-signed TLS listener: a
            # different origin, so drawing it must taint the canvas.
            self._send(
                "<html><head><title>NOR Smoke Fingerprint</title></head>"
                "<body><script>"
                "window.__nor={done:false};"
                "window.__norTaintUrl='https://127.0.0.1:%d/pixel.png';"
                "setTimeout(function(){"
                "var N=window.__nor;"
                "function audioNavPart(){"
                " try{"
                "  var AC=window.OfflineAudioContext"
                "   ||window.webkitOfflineAudioContext;"
                "  if(!AC){N.audio='unavailable';navPart();return;}"
                # (a) manual-buffer copyFromChannel probe: the wrapper
                # scales every copied sample by the per-site factor in
                # [0.999, 1.000) — written 0.5s must read back in
                # [0.4995, 0.5), identically twice.
                "  var ctxA=new AC(1,4096,44100);"
                "  var bufA=ctxA.createBuffer(1,512,44100);"
                "  var w=bufA.getChannelData(0);"
                "  for(var wi=0;wi<512;wi=wi+1)w[wi]=0.5;"
                "  var d1=new Float32Array(512);"
                "  bufA.copyFromChannel(d1,0);"
                "  var d2=new Float32Array(512);"
                "  bufA.copyFromChannel(d2,0);"
                "  var mn=1,mx=0,det=true,scaled=false;"
                "  for(var di=0;di<512;di=di+1){"
                "   if(d1[di]!==d2[di])det=false;"
                "   if(d1[di]<mn)mn=d1[di];"
                "   if(d1[di]>mx)mx=d1[di];"
                "   if(d1[di]<0.5)scaled=true;"
                "  }"
                "  N.audioCopyDeterministic=det;"
                "  N.audioCopyScaled=scaled;"
                "  N.audioCopyMin=mn;N.audioCopyMax=mx;"
                # (b) the classic fingerprint graph (oscillator through
                # a compressor) rendered twice: identical sums in-session.
                "  var render=function(cb){"
                "   var ctx=new AC(1,5000,44100);"
                "   var osc=ctx.createOscillator();"
                "   osc.type='triangle';osc.frequency.value=10000;"
                "   var comp=ctx.createDynamicsCompressor();"
                "   comp.threshold.value=-50;comp.knee.value=40;"
                "   comp.ratio.value=12;comp.attack.value=0;"
                "   comp.release.value=0.25;"
                "   osc.connect(comp);comp.connect(ctx.destination);"
                "   osc.start(0);"
                "   ctx.startRendering().then(function(rendered){"
                "    var ch=rendered.getChannelData(0);"
                "    var sum=0;"
                "    for(var si=0;si<ch.length;si=si+1)sum=sum+Math.abs(ch[si]);"
                "    cb(sum);"
                "   },function(){cb(NaN);});"
                "  };"
                "  render(function(sumA){"
                "   render(function(sumB){"
                "    N.audioRenderSum=sumA;"
                "    N.audioRenderDeterministic=(sumA===sumB);"
                "    navPart();"
                "   });"
                "  });"
                " }catch(eAudio){N.audioError=String(eAudio);navPart();}"
                "}"
                "function navPart(){"
                " try{"
                "  var hc1=navigator.hardwareConcurrency;"
                "  var hc2=navigator.hardwareConcurrency;"
                "  N.navHwConcurrency=hc1;"
                "  N.navHwStable=(hc1===hc2);"
                "  N.navHwPlausible=(typeof hc1==='number'&&hc1>=1"
                "   &&hc1===Math.floor(hc1));"
                "  var dm=navigator.deviceMemory;"
                "  N.navDeviceMemory=(dm===undefined)?null:dm;"
                "  if(typeof dm==='number')"
                "   N.navMemPlausible=[2,4,8,16,32].indexOf(dm)>=0||dm<2;"
                "  fontsPart();"
                " }catch(eNav){N.navError=String(eNav);fontsPart();}"
                "}"
                "function fontsPart(){"
                " try{"
                "  if(typeof window.queryLocalFonts!=='function')"
                "   {N.localFonts='unavailable';taintPart();return;}"
                "  window.queryLocalFonts().then(function(fonts){"
                "   N.localFonts=(fonts&&fonts.length)?'granted':'granted-empty';"
                "   taintPart();"
                "  },function(err){"
                "   N.localFonts='denied';"
                "   taintPart();"
                "  });"
                " }catch(eF){N.localFonts='error';taintPart();}"
                "}"
                "function taintPart(){"
                " try{"
                "  var src=window.__norTaintUrl;"
                "  if(!src){N.taint='unavailable';N.done=true;return;}"
                "  var im=new Image();"
                "  im.onload=function(){"
                "   try{"
                "    var c4=document.createElement('canvas');"
                "    c4.width=8;c4.height=8;"
                "    var x4=c4.getContext('2d');"
                "    x4.drawImage(im,0,0);"
                "    try{c4.toDataURL();N.taint='no-throw';}"
                "    catch(e4){N.taint='throws';}"
                "    N.done=true;"
                "   }catch(e5){N.taint='error';N.done=true;}};"
                "  im.onerror=function(){N.taint='unavailable';N.done=true;};"
                "  im.src=src;"
                " }catch(err3){N.taint='error';N.done=true;}"
                "}"
                "function webglPart(){"
                " try{"
                "  var c3=document.createElement('canvas');"
                "  c3.width=64;c3.height=64;"
                "  var gl=c3.getContext('webgl')||c3.getContext('experimental-webgl');"
                "  if(!gl){N.webgl='unavailable';audioNavPart();return;}"
                "  N.webgl='ok';"
                "  N.webglVersion=String(gl.getParameter(gl.VERSION));"
                "  var ext=gl.getExtension('WEBGL_debug_renderer_info');"
                "  var sup=gl.getSupportedExtensions()||[];"
                "  N.debugExtNull=(ext===null||ext===undefined||ext===false);"
                "  N.debugExtInSupported=sup.indexOf('WEBGL_debug_renderer_info')>=0;"
                "  N.someOtherExt=sup.length>0;"
                "  gl.clearColor(0.25,0.5,0.75,1.0);"
                "  gl.clear(gl.COLOR_BUFFER_BIT);"
                # Reference from an unperturbed tiny read (reads below 16
                # pixels stay exact by design), NOT from a hard-coded byte
                # value: GL float->byte rounding must not matter here.
                "  var one=new Uint8Array(4);"
                "  gl.readPixels(0,0,1,1,gl.RGBA,gl.UNSIGNED_BYTE,one);"
                "  var nine=new Uint8Array(36);"
                "  gl.readPixels(0,0,3,3,gl.RGBA,gl.UNSIGNED_BYTE,nine);"
                "  var tinyExact=true;"
                "  for(var q=0;q<9;q++){"
                "   if(nine[q*4]!==one[0]||nine[q*4+1]!==one[1]"
                "    ||nine[q*4+2]!==one[2]||nine[q*4+3]!==one[3])"
                "   {tinyExact=false;break;}}"
                "  N.tinyReadExact=tinyExact;"
                "  var p1=new Uint8Array(64*64*4);"
                "  gl.readPixels(0,0,64,64,gl.RGBA,gl.UNSIGNED_BYTE,p1);"
                "  var p2=new Uint8Array(64*64*4);"
                "  gl.readPixels(0,0,64,64,gl.RGBA,gl.UNSIGNED_BYTE,p2);"
                "  var rsame=true;"
                "  for(var i2=0;i2<p1.length;i2++)"
                "   if(p1[i2]!==p2[i2]){rsame=false;break;}"
                "  N.readPixelsDeterministic=rsame;"
                "  var wdev=0,wmax=0,woffs=[];"
                "  for(var j2=0;j2<p1.length;j2++){"
                "   var e2=Math.abs(p1[j2]-one[j2&3]);"
                "   if(e2>0){wdev++;if(e2>wmax)wmax=e2;woffs.push(j2);}}"
                "  N.webglDevCount=wdev;N.webglMaxDev=wmax;"
                "  var gl2=c3.getContext('webgl2');"
                "  if(gl2){N.webgl2Usable=true;"
                "   N.webgl2DebugExtNull=gl2.getExtension('WEBGL_debug_renderer_info')===null;}"
                " }catch(err2){N.webglError=String(err2);}"
                " audioNavPart();"
                "}"
                "try{"
                "  var c=document.createElement('canvas');"
                "  c.width=300;c.height=150;"
                "  var ctx=c.getContext('2d',{willReadFrequently:true});"
                "  ctx.fillStyle='#c0ffee';"
                "  ctx.fillRect(0,0,300,150);"
                "  var d1=c.toDataURL(),d2=c.toDataURL();"
                "  N.canvasDeterministic=(d1===d2);"
                "  var g1=ctx.getImageData(0,0,300,150);"
                "  var g2=ctx.getImageData(0,0,300,150);"
                "  var gsame=g1.data.length===g2.data.length;"
                "  if(gsame)for(var i=0;i<g1.data.length;i++)"
                "   if(g1.data[i]!==g2.data[i]){gsame=false;break;}"
                "  N.getImageDataDeterministic=gsame;"
                "  var base=[192,255,238,255];"
                "  var dev=0,maxd=0,offs=[];"
                "  for(var j=0;j<g1.data.length;j++){"
                "   var e=Math.abs(g1.data[j]-base[j&3]);"
                "   if(e>0){dev++;if(e>maxd)maxd=e;offs.push(j);}}"
                "  N.canvasDevCount=dev;N.canvasMaxDev=maxd;"
                "  N.canvasOffsets=offs.join(',');"
                "  var img=new Image();"
                "  img.onload=function(){"
                "   try{"
                "    var c2=document.createElement('canvas');"
                "    c2.width=300;c2.height=150;"
                "    var x2=c2.getContext('2d');"
                "    x2.drawImage(img,0,0);"
                "    var gg=x2.getImageData(0,0,300,150);"
                "    var d3=0,m3=0;"
                "    for(var k=0;k<gg.data.length;k++){"
                "     var e3=Math.abs(gg.data[k]-base[k&3]);"
                "     if(e3>0){d3++;if(e3>m3)m3=e3;}}"
                "    N.encodedDevCount=d3;N.encodedMaxDev=m3;"
                "    N.encodedDeterministic=(c.toDataURL()===d1);"
                "    webglPart();"
                "   }catch(err){N.encodedError=String(err);webglPart();}};"
                "  img.onerror=function(){N.encodedError='decode-failed';webglPart();};"
                "  img.src=d1;"
                " }catch(err){N.canvasError=String(err);webglPart();}"
                "},250);"
                "</script></body></html>" % (self.server.server_address[1] + 1))
        elif path == "/translate-page":
            # Full-page translation probe: an English page with several
            # text nodes, one translate="no" island (must stay original),
            # one <code> block (skipped by design) and a declared lang.
            self._send(
                "<html lang=\"en\"><head><title>Translation Smoke Page</title>"
                + STYLE + "</head><body>"
                "<h1 id=\"head\">Smoke translation headline</h1>"
                "<p id=\"para\">This paragraph carries the probe marker.</p>"
                "<p id=\"keep\"><span translate=\"no\">DO NOT TRANSLATE ME</span></p>"
                "<pre><code>code stays untouched</code></pre>"
                "</body></html>")
        elif path == "/languages":
            # LibreTranslate-compatible language list.
            self._send_json([
                {"code": "en", "name": "English"},
                {"code": "fr", "name": "French"},
                {"code": "ar", "name": "Arabic"},
            ])
        elif path == "/shorts":
            # YouTube-Shorts-like viewport probe: a full-height dark stage
            # with a description panel pinned to the very bottom of the
            # viewport (fixed, bottom: 0). If ANY browser chrome (e.g. the
            # old permanent status bar) still took layout space, the panel
            # would be pushed out of the visible area and the marker row
            # (the #ff00aa stripe at the panel's bottom edge) would not be
            # at the window's bottom pixels. The smoke test asserts exactly
            # that through a screenshot.
            self._send(
                "<html><head><title>NOR Smoke Shorts</title>"
                "<style>"
                "html,body{margin:0;padding:0;height:100%;background:#0b0a10;}"
                "#stage{display:flex;align-items:center;justify-content:center;"
                "height:100%;color:#ddd;font:16px sans-serif;}"
                "#desc{position:fixed;left:0;right:0;bottom:0;"
                "background:#17141f;color:#e8e4f0;padding:14px 18px;"
                "font:13px sans-serif;}"
                "#marker{position:fixed;left:0;right:0;bottom:0;height:4px;"
                "background:#ff00aa;}"
                "</style></head><body>"
                '<div id="stage">Shorts viewport probe</div>'
                '<div id="desc">Description panel: title, channel, likes and '
                "comments stay fully visible and clickable at the bottom of "
                'the viewport. <a href="/hello">a link</a></div>'
                '<div id="marker"></div>'
                "</body></html>")
        elif path == "/sb-links":
            # Safe Browsing E2E fixture: navigations to a RESERVED example
            # domain (blocked.example.org is IANA-reserved and never
            # resolves) exercising every blocked path: direct link, a
            # 30x redirect, target=_blank popup and an embedded iframe.
            self._send(
                "<html><head><title>NOR Smoke SB links</title></head><body>"
                '<h1>Safe Browsing link fixture</h1>'
                '<p><a id="direct" href="http://blocked.example.org/page">direct</a></p>'
                '<p><a id="redir" href="/sb-redirect">redirect</a></p>'
                '<p><a id="popup" href="http://blocked.example.org/popup" target="_blank">popup</a></p>'
                '<p><a id="frame" href="/sb-iframe">frame</a></p>'
                '<p><a id="allowed" href="/hello">allowed page</a></p>'
                "</body></html>")
        elif path == "/sb-redirect":
            # 30x redirect onto a Safe-Browsing-blocked host.
            self.send_response(302)
            self.send_header("Location", "http://blocked.example.org/redirected")
            self.send_header("Content-Length", "0")
            self.end_headers()
        elif path == "/sb-iframe":
            # Allowed page embedding a blocked iframe: the frame must be
            # hard-blocked at the request level while the page itself loads.
            self._send(
                "<html><head><title>NOR Smoke SB iframe</title></head><body>"
                "<h1>Parent page (allowed)</h1>"
                '<iframe id="frame" src="http://blocked.example.org/embed" '
                'width="300" height="120"></iframe>'
                "</body></html>")
        elif path == "/sb-adult":
            # Plain-domain category list (adult_content), plausible for the
            # updater (>= 256 bytes, >= 25 parseable domains, plain format).
            lines = ["# NOR test list: adult_content", ""]
            lines += [f"adult-{i}.sb-test.example" for i in range(60)]
            self._send_text("\n".join(lines))
        elif path == "/sb-gambling":
            # hosts-format category list (gambling).
            lines = ["# NOR test list: gambling", ""]
            lines += [f"0.0.0.0 gamble-{i}.sb-test.example" for i in range(60)]
            self._send_text("\n".join(lines))
        elif path == "/sb-corrupt":
            # Not a domain list at all: an HTML error page the updater must
            # refuse to commit (fail-safe: the previous DB stays in use).
            self._send(
                "<html><head><title>Gateway error</title></head>"
                "<body><h1>503 Upstream unavailable</h1></body></html>",
                code=200)
        elif path == "/sb-junky":
            # CPU-01 shape: plausible-looking (>= 256 bytes, every line
            # domain-like) with enough candidate lines to pass the cheap
            # GUI-thread gates, but too few VALID domains (whole-suffix
            # entries are rejected by normalizeHost) - the worker-side
            # authoritative parse must reject the whole list.
            lines = ["# NOR test list: junky (worker-rejected)"]
            lines += [f"junky-{i}.sb-test.example" for i in range(5)]
            lines += [".co.uk" for _ in range(40)]
            self._send_text("\n".join(lines))
        else:
            self._send("<html><head><title>NOR Smoke 404</title></head>"
                       "<body><h1>Not found</h1></body></html>", code=404)

    def do_POST(self):
        # LibreTranslate-compatible mock: POST /translate implements the
        # documented queued-input shape ("q" as an array) and answers an
        # aligned array plus the detected language. Each segment is echoed
        # with a marker suffix so the E2E smoke test can verify that the
        # exact text node made it to the service and back.
        path = urlparse(self.path).path
        if path == "/translate":
            length = int(self.headers.get("Content-Length") or 0)
            raw = self.rfile.read(length) if length else b"{}"
            try:
                payload = json.loads(raw.decode("utf-8"))
            except ValueError:
                payload = {}
            q = payload.get("q")
            target = str(payload.get("target", ""))
            if isinstance(q, list):
                out = [str(s) + "-" + target.upper() for s in q]
            elif isinstance(q, str):
                out = q + "-" + target.upper()
            else:
                self._send_json({"error": "missing q"}, code=400)
                return
            self._send_json({
                "translatedText": out,
                "detectedLanguage": {"language": "en", "confidence": 0.98},
            })
        else:
            self._send_json({"error": "not found"}, code=404)

    def _send_json(self, obj, code: int = 200):
        payload = json.dumps(obj).encode("utf-8")
        self.send_response(code)
        self.send_header("Content-Type", "application/json")
        self.send_header("Cache-Control", "no-store")
        self.send_header("Content-Length", str(len(payload)))
        self.end_headers()
        self.wfile.write(payload)


def main():
    port = int(sys.argv[1]) if len(sys.argv) > 1 else 8377
    server = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    print(f"NOR test server listening on http://127.0.0.1:{port}", flush=True)

    # Optional TLS listener (port + 1) with a freshly self-signed
    # certificate: used by the TLS-rejection smoke test. A self-signed
    # certificate must always be rejected by the browser.
    tls_port = port + 1
    tls_server = None
    try:
        import tempfile
        import subprocess
        import ssl
        with tempfile.TemporaryDirectory() as tmp:
            key = os.path.join(tmp, "key.pem")
            cert = os.path.join(tmp, "cert.pem")
            subprocess.run(
                ["openssl", "req", "-x509", "-newkey", "rsa:2048",
                 "-keyout", key, "-out", cert, "-days", "2", "-nodes",
                 "-subj", "/CN=127.0.0.1",
                 "-addext", "subjectAltName=IP:127.0.0.1"],
                check=True, capture_output=True)
            tls_server = ThreadingHTTPServer(("127.0.0.1", tls_port), Handler)
            ctx = ssl.SSLContext(ssl.PROTOCOL_TLS_SERVER)
            ctx.load_cert_chain(cert, key)
            tls_server.socket = ctx.wrap_socket(tls_server.socket, server_side=True)
            print(f"NOR test TLS server listening on https://127.0.0.1:{tls_port}", flush=True)
    except Exception as exc:  # TLS optional
        print(f"TLS listener unavailable: {exc}", flush=True)
        tls_server = None

    try:
        if tls_server:
            import threading
            threading.Thread(target=tls_server.serve_forever, daemon=True).start()
        server.serve_forever()
    except KeyboardInterrupt:
        pass


if __name__ == "__main__":
    main()
