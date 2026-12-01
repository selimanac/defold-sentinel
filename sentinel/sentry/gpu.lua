--- GPU context from Defold's graphics adapter info and the native extension.
local const  = require("sentinel.sentry.const")
local data   = require("sentinel.sentry.data")
local utils  = require("sentinel.sentry.utils")
local config = require("sentinel.sentry.config")
local fields = require("sentinel.sentry.fields")

local M      = {}

---@param family string|nil Defold adapter family
---@return string|nil api_type
function M.adapter_family_to_api_type(family)
    if family == nil then
        return nil
    end
    return const.ADAPTER_API_TYPES[family]
end

---@param adapter_info table|nil
---@return string|nil version "major.minor"
function M.make_adapter_version(adapter_info)
    if type(adapter_info) ~= "table" then
        return nil
    end

    local major = adapter_info.version_major
    local minor = adapter_info.version_minor
    if type(major) == "number" and type(minor) == "number" then
        return tostring(major) .. "." .. tostring(minor)
    end

    return nil
end

---@param features table|nil
---@param feature_id any
---@return boolean|nil has nil when unknown
function M.has_feature(features, feature_id)
    if type(features) ~= "table" or feature_id == nil then
        return nil
    end

    for i = 1, #features do
        if features[i] == feature_id then
            return true
        end
    end

    return false
end

--- Copies the adapter info for `event.extra.defold_graphics`, with at most `gpu_extensions_limit` extensions.
---@param adapter_info table|nil
---@return table|nil
function M.copy_defold_graphics_info(adapter_info)
    if type(adapter_info) ~= "table" then
        return nil
    end

    local info = {}
    utils.set_present_field(info, "family", adapter_info.family)
    utils.set_present_field(info, "version_major", adapter_info.version_major)
    utils.set_present_field(info, "version_minor", adapter_info.version_minor)

    if type(adapter_info.limits) == "table" then
        info.limits = utils.copy_table(adapter_info.limits)
    end
    if type(adapter_info.features) == "table" then
        info.features = utils.copy_table(adapter_info.features)
    end

    local extensions = adapter_info.extensions
    local extensions_count = type(extensions) == "table" and #extensions or 0
    local limit = config.get_gpu_extensions_limit()
    info.extensions_count = extensions_count
    info.extensions_truncated = extensions_count > limit

    if extensions_count > 0 and limit > 0 then
        info.extensions = {}
        for i = 1, math.min(extensions_count, limit) do
            info.extensions[i] = extensions[i]
        end
    end

    return next(info) and info or nil
end

---@return table|nil adapter_info `graphics.get_adapter_info()`, or nil when unavailable
function M.collect_defold_graphics_info()
    local graphics_module = utils.get_global_table("graphics")
    if not graphics_module then
        return nil
    end

    local adapter_info = utils.safe_call(graphics_module.get_adapter_info)
    if type(adapter_info) ~= "table" then
        return nil
    end

    return adapter_info
end

---@return table|nil info `sentinel_native.get_gpu_info()`, or nil when unavailable
function M.collect_native_gpu_info()
    local native_module = utils.get_global_table(const.NATIVE_MODULE)
    if not native_module then
        return nil
    end

    local gpu_info = utils.safe_call(native_module.get_gpu_info)
    if type(gpu_info) ~= "table" then
        return nil
    end

    return gpu_info
end

--- Builds Sentry `contexts.gpu`. Native values win; Defold adapter info fills the gaps.
---@param adapter_info table|nil
---@param native_info table|nil
---@return table|nil
function M.make_gpu_context(adapter_info, native_info)
    local context = {}
    native_info = type(native_info) == "table" and native_info or {}

    utils.set_present_field(context, "name", native_info.name or native_info.renderer)
    utils.set_present_field(context, "vendor_name", native_info.vendor_name)
    utils.set_present_field(context, "vendor_id", native_info.vendor_id)
    utils.set_present_field(context, "id", native_info.id or native_info.device_id)
    utils.set_present_field(context, "device_id", native_info.device_id)
    utils.set_present_field(context, "version", native_info.version or M.make_adapter_version(adapter_info))
    utils.set_present_field(context, "driver_version", native_info.driver_version)
    utils.set_present_field(context, "api_type", native_info.api_type or M.adapter_family_to_api_type(adapter_info and adapter_info.family))
    utils.set_present_field(context, "memory_size", native_info.memory_size)
    utils.set_present_field(context, "graphics_shader_level", native_info.graphics_shader_level)

    if type(adapter_info) == "table" then
        if type(adapter_info.limits) == "table" then
            utils.set_present_field(context, "max_texture_size", adapter_info.limits.max_texture_size_2d)
        end

        local graphics_module = utils.get_global_table("graphics")
        local features = adapter_info.features
        local compute_id = graphics_module and graphics_module.CONTEXT_FEATURE_COMPUTE_SHADER or nil
        local instancing_id = graphics_module and graphics_module.CONTEXT_FEATURE_INSTANCING or nil
        utils.set_present_field(context, "supports_compute_shaders", M.has_feature(features, compute_id))
        utils.set_present_field(context, "supports_draw_call_instancing", M.has_feature(features, instancing_id))
    end

    return next(context) and context or nil
end

--- Collects the GPU info once, during init.
---@return sentinel.GpuInfo|nil
function M.collect()
    if type(data.config) == "table" and data.config.collect_gpu_info == false then
        return nil
    end

    local adapter_info = M.collect_defold_graphics_info()
    local native_info = M.collect_native_gpu_info()
    local gpu_context = M.make_gpu_context(adapter_info, native_info)
    local defold_graphics = M.copy_defold_graphics_info(adapter_info)

    if not gpu_context and not defold_graphics then
        return nil
    end

    return {
        context = gpu_context,
        defold_graphics = defold_graphics
    }
end

--- Adds `contexts.gpu`, the gpu.* tags and `extra.defold_graphics` to an event.
---@param event sentinel.Event
function M.apply(event)
    local gpu_info = data.gpu_info
    if type(gpu_info) ~= "table" then
        return
    end

    if type(gpu_info.context) == "table" and next(gpu_info.context) ~= nil then
        event.contexts = event.contexts or {}
        event.contexts.gpu = utils.copy_table(gpu_info.context)

        fields.set_tag_field(event.tags, "gpu.api_type", gpu_info.context.api_type)
        fields.set_tag_field(event.tags, "gpu.vendor_name", gpu_info.context.vendor_name)
        fields.set_tag_field(event.tags, "gpu.vendor_id", gpu_info.context.vendor_id)
    end

    if type(gpu_info.defold_graphics) == "table" and next(gpu_info.defold_graphics) ~= nil then
        event.extra = event.extra or {}
        event.extra.defold_graphics = utils.copy_table(gpu_info.defold_graphics)
    end
end

return M
