// The WebKitGTK launcher on Linux (the Windows one is WebView2).
export const IS_LINUX = /Linux/.test(navigator.userAgent) && !/Android/.test(navigator.userAgent);

// The value saved in launcher.json (src-tauri/src/host.rs).
export const NATIVE_RUNNER = 'native';
export const nativeGame = (runner) => IS_LINUX && (runner ?? '').trim() === NATIVE_RUNNER;
