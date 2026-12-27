// SPDX-License-Identifier: MIT
const dashboard = document.querySelector("#dashboard");
const restart = document.querySelector("#restart");
const canvas = document.querySelector("canvas");
const context = canvas.getContext("2d", { alpha: false });
const status = document.querySelector("#status");
const nav = document.querySelector("nav");
const volume = document.querySelector("#volume");
const actions = document.querySelector("#actions");
const width = canvas.width;
const height = canvas.height;
const image = context.createImageData(width, height);

function expand5(value) {
  return (value << 3) | (value >> 2);
}

function start({ exports: lab }) {
  const buttons = [];
  const decoder = new TextDecoder();
  const focusAction = () => actions.firstElementChild.focus({ preventScroll: true });

  function render() {
    const source = new Uint16Array(lab.memory.buffer, lab.web_pixels(), width * height);
    const rgba = image.data;
    for (let i = 0, j = 0; i < source.length; i++) {
      const color = source[i];
      const green = (color >> 5) & 63;
      rgba[j++] = expand5(color >> 11);
      rgba[j++] = (green << 2) | (green >> 4);
      rgba[j++] = expand5(color & 31);
      rgba[j++] = 255;
    }
    context.putImageData(image, 0, 0);

    const bytes = new Uint8Array(lab.memory.buffer);
    const string = pointer => decoder.decode(bytes.subarray(pointer, bytes.indexOf(0, pointer)));
    let screen = "";
    let i = 0;
    for (let pointer; (pointer = lab.web_control(i)); i++) {
      const [x, y, w, h, label, selected] = new Int32Array(bytes.buffer, pointer, 6);
      const name = string(label);
      let button = buttons[i];
      if (!button) {
        button = document.createElement("button");
        button.type = "button";
        button.addEventListener("click", (event) => {
          const previousGps = lab.lab_showing_gps();
          if (lab.lab_tap(Number(button.dataset.x), Number(button.dataset.y)) === 1) {
            dashboard.hidden = true;
            restart.hidden = false;
            restart.focus();
            return;
          }
          const previousScreen = nav.querySelector('[aria-current="page"]');
          render();
          if (event.detail === 0 && (previousGps !== lab.lab_showing_gps() ||
              previousScreen !== nav.querySelector('[aria-current="page"]'))) {
            focusAction();
          }
        });
        const group = i < 4 ? nav : i < 6 ? volume : i === 6 ? dashboard : actions;
        group.append(button);
        buttons.push(button);
      }
      button.hidden = false;
      button.dataset.x = x + Math.floor(w / 2);
      button.dataset.y = y + Math.floor(h / 2);
      button.style.left = `${100 * x / width}%`;
      button.style.top = `${100 * y / height}%`;
      button.style.width = `${100 * w / width}%`;
      button.style.height = `${100 * h / height}%`;
      button.setAttribute("aria-label", name);
      button.removeAttribute("aria-current");
      button.removeAttribute("aria-pressed");
      if (i < 4 && selected) {
        button.setAttribute("aria-current", "page");
        screen = name;
      } else if (i >= 7 && selected >= 0) {
        button.setAttribute("aria-pressed", String(Boolean(selected)));
        if (selected && lab.web_rt())
          screen = [screen, name, string(lab.web_rt()) || "Sans RDS"].join(". ");
      }
    }
    for (; i < buttons.length; i++) {
      buttons[i].hidden = true;
    }
    if (lab.lab_showing_gps()) {
      screen = "GPS simulé. Latitude 48,8584 nord, longitude 2,2945 est. " +
               "8 satellites, altitude 35 mètres, midi UTC";
    }
    const message = `Écran ${screen}. Volume de démo ${lab.lab_volume()} sur 10.`;
    if (status.textContent !== message) {
      status.textContent = message;
    }
  }

  function reset() {
    lab.lab_reset();
    lab.web_gps(2, 43200); // LAB_GPS_FIX, noon UTC
    render();
  }

  restart.addEventListener("click", () => {
    restart.hidden = true;
    dashboard.hidden = false;
    reset();
    focusAction();
  });
  status.classList.add("visually-hidden");
  reset();
}

try {
  const bytes = Uint8Array.from(atob(wasm), ch => ch.charCodeAt(0));
  const { instance } = await WebAssembly.instantiate(bytes);
  start(instance);
} catch (error) {
  status.textContent = "Impossible de charger le tableau de bord.";
  status.classList.remove("visually-hidden");
  console.error(error);
}
