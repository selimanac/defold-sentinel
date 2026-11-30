// Browser-side helpers for sentinel_native (see src/ext.cpp, DM_PLATFORM_HTML5).

var LibrarySentinel = {
    // Writes "vendor\nrenderer\nversion\nshading language version" into
    // `buffer` and returns 1, or returns 0 when WebGL is unavailable.
    //
    // A short-lived WebGL context is used so this works for both the WebGL
    // and WebGPU backends. The result is cached on the native side, so this
    // runs once.
    SentinelWebGetGpuInfo__deps: ["$stringToUTF8"],
    SentinelWebGetGpuInfo__proxy: "sync",
    SentinelWebGetGpuInfo: function (buffer, buffer_size) {
        try {
            if (typeof document === "undefined") {
                return 0;
            }

            var canvas = document.createElement("canvas");
            var gl = canvas.getContext("webgl2") || canvas.getContext("webgl") || canvas.getContext("experimental-webgl");
            if (!gl) {
                return 0;
            }

            var vendor = gl.getParameter(gl.VENDOR) || "";
            var renderer = gl.getParameter(gl.RENDERER) || "";

            // Chromium and Safari report a generic "WebKit"/"WebKit WebGL"
            // unless the debug extension is queried. Firefox already returns a
            // sanitized real renderer and warns when the extension is used.
            if (renderer === "" || renderer === "WebKit WebGL" || vendor === "WebKit") {
                var debug_info = gl.getExtension("WEBGL_debug_renderer_info");
                if (debug_info) {
                    vendor = gl.getParameter(debug_info.UNMASKED_VENDOR_WEBGL) || vendor;
                    renderer = gl.getParameter(debug_info.UNMASKED_RENDERER_WEBGL) || renderer;
                }
            }

            var version = gl.getParameter(gl.VERSION) || "";
            var shading_language_version = gl.getParameter(gl.SHADING_LANGUAGE_VERSION) || "";

            var lose_context = gl.getExtension("WEBGL_lose_context");
            if (lose_context) {
                lose_context.loseContext();
            }

            var clean = function (value) {
                return String(value).replace(/[\r\n]+/g, " ");
            };
            var text = [clean(vendor), clean(renderer), clean(version), clean(shading_language_version)].join("\n");
            stringToUTF8(text, buffer, buffer_size);
            return 1;
        } catch (e) {
            return 0;
        }
    },

    SentinelWebGetProcessorCount__proxy: "sync",
    SentinelWebGetProcessorCount: function () {
        try {
            return (typeof navigator !== "undefined" && navigator.hardwareConcurrency) | 0;
        } catch (e) {
            return 0;
        }
    },

    // navigator.deviceMemory is Chromium-only, in GiB, rounded down to a
    // power of two and capped (8 by default).
    SentinelWebGetDeviceMemoryGB__proxy: "sync",
    SentinelWebGetDeviceMemoryGB: function () {
        try {
            return (typeof navigator !== "undefined" && +navigator.deviceMemory) || 0;
        } catch (e) {
            return 0;
        }
    }
};

if (typeof addToLibrary === "function") {
    addToLibrary(LibrarySentinel);
} else {
    mergeInto(LibraryManager.library, LibrarySentinel);
}
