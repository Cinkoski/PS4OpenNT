// SPDX-License-Identifier: GPL-3.0-or-later
const width = 640;
const height = 192;
const selectedScene = new URLSearchParams(location.search).get('scene');
const frame = () => new Promise(resolve => {
  const timer = setTimeout(resolve, 250);
  requestAnimationFrame(() => {
    clearTimeout(timer);
    resolve();
  });
});

function canvasContext(software) {
  const canvas = document.createElement('canvas');
  canvas.width = width;
  canvas.height = height;
  if (!software) document.body.append(canvas);
  return canvas.getContext('2d', {alpha: false, willReadFrequently: software});
}

const operations = {
  background(ctx) {
    ctx.fillStyle = '#e8e8e8';
    ctx.fillRect(0, 0, width, height);
  },
  gradient(ctx) {
    const gradient = ctx.createLinearGradient(0, 0, 0, height);
    gradient.addColorStop(0, '#505050');
    gradient.addColorStop(1, '#d0d0d0');
    ctx.fillStyle = gradient;
    ctx.fillRect(0, 0, width, height);
  },
  clip(ctx) {
    ctx.save();
    ctx.beginPath();
    ctx.rect(16, 12, 608, 168);
    ctx.clip();
  },
  blend(ctx) {
    ctx.fillStyle = 'rgba(24,48,72,.5)';
    ctx.fillRect(4, 144, 352, 40);
  },
  opaqueRect(ctx) {
    ctx.fillStyle = '#183048';
    ctx.fillRect(4, 144, 352, 40);
  },
  opaquePath(ctx) {
    ctx.fillStyle = '#183048';
    ctx.beginPath();
    ctx.moveTo(4, 144);
    ctx.lineTo(356, 144);
    ctx.lineTo(356, 184);
    ctx.lineTo(4, 184);
    ctx.closePath();
    ctx.fill();
  },
  clearRect(ctx) {
    ctx.clearRect(4, 144, 352, 40);
  },
  triangle(ctx) {
    ctx.fillStyle = '#183048';
    ctx.beginPath();
    ctx.moveTo(4, 144);
    ctx.lineTo(356, 144);
    ctx.lineTo(132, 184);
    ctx.closePath();
    ctx.fill();
  },
  text(ctx) {
    ctx.font = '24px Arial';
    ctx.fillStyle = '#222';
    ctx.fillText('Chromium raster / ABC abc 0123', 24, 72);
  },
  restore(ctx) {
    ctx.restore();
  },
};

async function run() {
  const scenes = [
    ['background'],
    ['background', 'gradient'],
    ['background', 'opaqueRect'],
    ['background', 'opaquePath'],
    ['background', 'clearRect'],
    ['background', 'clip', 'opaqueRect', 'restore'],
    ['background', 'triangle'],
    ['background', 'blend'],
    ['background', 'clip', 'blend', 'restore'],
    ['background', 'text'],
    ['background', 'gradient', 'clip', 'blend', 'text', 'restore'],
  ];
  const selected = scenes.filter(scene => !selectedScene || scene.join('+') === selectedScene);
  if (!selected.length) throw Error(`Unknown scene: ${selectedScene}`);
  for (const scene of selected) {
    const gpu = canvasContext(false);
    const cpu = canvasContext(true);
    for (const operation of scene) {
      operations[operation](gpu);
      operations[operation](cpu);
    }
    await frame();
    await frame();
    const actual = gpu.getImageData(0, 0, width, height).data;
    const expected = cpu.getImageData(0, 0, width, height).data;
    let bad = 0;
    let first = '';
    for (let i = 0; i < actual.length; i += 4) {
      if (![0, 1, 2, 3].some(c => Math.abs(actual[i + c] - expected[i + c]) > 3)) continue;
      if (!bad) first = ` first=${(i / 4) % width},${Math.floor(i / 4 / width)}` +
        ` actual=${actual.slice(i, i + 4)} expected=${expected.slice(i, i + 4)}`;
      ++bad;
    }
    const line = `PS4_RASTER ${scene.join('+')} bad=${bad}/${width * height}${first}`;
    console.warn(line);
    document.querySelector('#result').append(`${line}\n`);
    gpu.canvas.remove();
  }
  console.warn('PS4_RASTER complete');
}

function testScissoredClear(textureTarget) {
  const canvas = document.createElement('canvas');
  canvas.width = width;
  canvas.height = height;
  const gl = canvas.getContext('webgl2', {alpha: false, antialias: false});
  if (!gl) {
    console.warn('PS4_RASTER WebGL2 scissored clear unavailable');
    return;
  }
  if (textureTarget) {
    const texture = gl.createTexture();
    gl.bindTexture(gl.TEXTURE_2D, texture);
    gl.texStorage2D(gl.TEXTURE_2D, 1, gl.RGBA8, width, height);
    const framebuffer = gl.createFramebuffer();
    gl.bindFramebuffer(gl.FRAMEBUFFER, framebuffer);
    gl.framebufferTexture2D(gl.FRAMEBUFFER, gl.COLOR_ATTACHMENT0, gl.TEXTURE_2D, texture, 0);
    const status = gl.checkFramebufferStatus(gl.FRAMEBUFFER);
    if (status !== gl.FRAMEBUFFER_COMPLETE) {
      console.error(`PS4_RASTER WebGL2 framebuffer incomplete status=${status}`);
      return;
    }
  }
  gl.clearColor(1, 0, 0, 1);
  gl.clear(gl.COLOR_BUFFER_BIT);
  gl.enable(gl.SCISSOR_TEST);
  gl.scissor(4, height - 184, 352, 40);
  gl.clearColor(0, 1, 0, 1);
  gl.clear(gl.COLOR_BUFFER_BIT);
  const rgba = new Uint8Array(width * height * 4);
  gl.readPixels(0, 0, width, height, gl.RGBA, gl.UNSIGNED_BYTE, rgba);
  let insideBad = 0;
  let outsideBad = 0;
  for (let y = 0; y < height; ++y) {
    for (let x = 0; x < width; ++x) {
      const i = 4 * (y * width + x);
      if (x >= 4 && x < 356 && y >= height - 184 && y < height - 144) {
        if (rgba[i] !== 0 || rgba[i + 1] !== 255) ++insideBad;
      } else if (rgba[i] !== 255 || rgba[i + 1] !== 0) {
        ++outsideBad;
      }
    }
  }
  const info = gl.getExtension('WEBGL_debug_renderer_info');
  const renderer = info ? gl.getParameter(info.UNMASKED_RENDERER_WEBGL) : 'unavailable';
  console.warn(`PS4_RASTER WebGL2 scissored clear target=${textureTarget ? 'RGBA8' : 'default'}` +
    ` insideBad=${insideBad}` +
    ` outsideBad=${outsideBad} error=${gl.getError()} renderer=${renderer}`);
}

if (!selectedScene) {
  testScissoredClear(false);
  testScissoredClear(true);
}
run().catch(error => console.error('PS4_RASTER failed', error));
