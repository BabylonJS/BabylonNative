#include "Program.h"

#include <arcana/tracing/trace_region.h>

#include <cassert>
#include <stdexcept>

namespace
{
    void InitUniformInfos(
        bgfx::ShaderHandle shader,
        const std::map<std::string, uint8_t>& uniformStages,
        const std::map<std::string, std::string>& uniformNames,
        std::map<uint16_t, Babylon::UniformInfo>& uniformInfos,
        std::map<std::string, uint16_t>& uniformNameToIndex,
        std::map<uint8_t, bgfx::UniformHandle>& samplerStates,
        std::map<uint8_t, bgfx::UniformHandle>& samplers)
    {
        const uint16_t numUniforms = bgfx::getShaderUniforms(shader);
        std::vector<bgfx::UniformHandle> uniforms{numUniforms};
        bgfx::getShaderUniforms(shader, uniforms.data(), gsl::narrow_cast<uint16_t>(uniforms.size()));

        for (uint16_t index = 0; index < numUniforms; index++)
        {
            bgfx::UniformInfo info{};
            const bgfx::UniformHandle handle = uniforms[index];
            bgfx::getUniformInfo(handle, info);
            const auto itStage = uniformStages.find(info.name);
            uniformInfos.emplace(std::make_pair(handle.idx, Babylon::UniformInfo{itStage == uniformStages.end() ? uint8_t{} : itStage->second, handle, info.type, info.num}));
            if (info.type == bgfx::UniformType::Sampler)
            {
                samplers.emplace(itStage == uniformStages.end() ? uint8_t{} : itStage->second, handle);
            }
            const auto originalName = uniformNames.find(info.name);
            const std::string_view compiledName{info.name};
            const std::string_view statePrefix{Babylon::Graphics::SAMPLER_STATE_UNIFORM_PREFIX};
            if (originalName == uniformNames.end() && compiledName.starts_with(statePrefix))
            {
                const auto sampler = uniformStages.find(std::string{compiledName.substr(statePrefix.size())});
                if (sampler != uniformStages.end())
                {
                    samplerStates.emplace(sampler->second, handle);
                    continue;
                }
            }
            uniformNameToIndex[originalName == uniformNames.end() ? info.name : originalName->second] = handle.idx;
        }
    }

    bgfx::ShaderHandle CreateShader(const std::shared_ptr<Babylon::Graphics::BgfxShaderInfo>& shaderInfo, gsl::span<const uint8_t> bytes)
    {
        using ShaderInfoPtr = std::shared_ptr<Babylon::Graphics::BgfxShaderInfo>;
        static auto ShaderInfoReleaseFn = [](void*, void* userData) {
            delete reinterpret_cast<ShaderInfoPtr*>(userData);
        };
        return bgfx::createShader(bgfx::makeRef(
            bytes.data(), static_cast<uint32_t>(bytes.size()),
            ShaderInfoReleaseFn, new ShaderInfoPtr{shaderInfo}));
    }
}

namespace Babylon
{
    Program::Program(Graphics::DeviceContext& deviceContext)
        : m_deviceContext{deviceContext}
        , m_deviceID{deviceContext.GetDeviceId()}
        , m_handle{bgfx::kInvalidHandle}
    {
    }

    Program::~Program()
    {
        Dispose();
    }

    void Program::Initialize(std::shared_ptr<Graphics::BgfxShaderInfo> shaderInfo)
    {
        std::lock_guard<std::mutex> lock{m_initializationMutex};
        if (m_disposed.load())
        {
            return;
        }
        arcana::trace_region region{"Program::Initialize"};

        auto vertexShader = CreateShader(shaderInfo, shaderInfo->VertexBytes);
        InitUniformInfos(vertexShader, shaderInfo->UniformStages, shaderInfo->UniformNames, m_uniformInfos, m_uniformNameToIndex, m_samplerStateUniforms, m_samplerUniforms);

        auto fragmentShader = CreateShader(shaderInfo, shaderInfo->FragmentBytes);
        InitUniformInfos(fragmentShader, shaderInfo->UniformStages, shaderInfo->UniformNames, m_uniformInfos, m_uniformNameToIndex, m_samplerStateUniforms, m_samplerUniforms);

        m_handle = bgfx::createProgram(vertexShader, fragmentShader, true);
        m_vertexAttributeLocations = shaderInfo->VertexAttributeLocations;

        std::map<std::string, uint32_t> builtInSlots = shaderInfo->BuiltInInstanceDataSlots;
        if (builtInSlots.empty())
        {
            uint32_t builtInCount{};
            for (const auto& [name, location] : m_vertexAttributeLocations)
            {
                builtInCount += Graphics::IsBuiltInInstanceAttributeName(name) ? 1 : 0;
            }
            uint32_t slot{builtInCount};
            for (const auto& [name, location] : m_vertexAttributeLocations)
            {
                if (Graphics::IsBuiltInInstanceAttributeName(name))
                {
                    builtInSlots.emplace(name, --slot);
                }
            }
        }

        m_builtInInstanceDataSlots.clear();
        for (const auto& [name, slot] : builtInSlots)
        {
            const auto location = m_vertexAttributeLocations.find(name);
            if (location == m_vertexAttributeLocations.end())
            {
                throw std::runtime_error{"Built-in instance attribute '" + name + "' has no shader location."};
            }
            if (slot >= Graphics::MAX_INSTANCE_DATA_SLOT_COUNT)
            {
                throw std::runtime_error{"Built-in instance attribute '" + name + "' has an invalid i_data slot."};
            }
            if (!m_builtInInstanceDataSlots.emplace(location->second, slot).second)
            {
                throw std::runtime_error{"Multiple built-in instance attributes use the same shader location."};
            }
        }

        // Cached rather than looked up per draw: DrawInternal consults this on every single draw,
        // and m_uniformInfos is stable for the lifetime of the program.
        m_renderTargetTransformUniform = GetUniformInfo(Graphics::RENDER_TARGET_TRANSFORM_UNIFORM_NAME);
    }

    void Program::InitializeCompute(std::shared_ptr<Graphics::BgfxShaderInfo> shaderInfo)
    {
        std::lock_guard<std::mutex> lock{m_initializationMutex};
        if (m_disposed.load())
        {
            return;
        }
        InitializeComputeUnlocked(shaderInfo);
    }

    void Program::InitializeComputeUnlocked(const std::shared_ptr<Graphics::BgfxShaderInfo>& shaderInfo)
    {
        arcana::trace_region region{"Program::InitializeCompute"};

        auto computeShader = CreateShader(shaderInfo, shaderInfo->ComputeBytes);
        InitUniformInfos(computeShader, shaderInfo->UniformStages, shaderInfo->UniformNames, m_uniformInfos, m_uniformNameToIndex, m_samplerStateUniforms, m_samplerUniforms);

        m_handle = bgfx::createProgram(computeShader, true);
    }

    void Program::InitializeTransformFeedback(std::shared_ptr<Graphics::BgfxShaderInfo> shaderInfo)
    {
        std::lock_guard<std::mutex> lock{m_initializationMutex};
        if (m_disposed.load())
        {
            return;
        }
        InitializeComputeUnlocked(shaderInfo);
        m_vertexAttributeLocations = shaderInfo->VertexAttributeLocations;
        m_transformFeedbackParams = GetUniformInfo(Graphics::TRANSFORM_FEEDBACK_PARAMS_UNIFORM);
        m_transformFeedbackInputLayout = GetUniformInfo(Graphics::TRANSFORM_FEEDBACK_INPUT_LAYOUT_UNIFORM);
        if (m_transformFeedbackParams == nullptr)
        {
            throw std::runtime_error{"Transform feedback program is missing its parameter uniform."};
        }
        m_transformFeedbackInputCount = static_cast<uint32_t>(m_vertexAttributeLocations.size());
    }

    void Program::SetSources(std::string vertexSource, std::string fragmentSource)
    {
        m_vertexSource = std::move(vertexSource);
        m_fragmentSource = std::move(fragmentSource);
    }

    bgfx::ProgramHandle Program::GetOrCreateInstancedVariant(const std::map<std::string, uint32_t>& instancedAttributes, ShaderProvider& shaderProvider)
    {
        if (instancedAttributes.empty())
        {
            return m_handle;
        }

        const auto it = m_instancedVariants.find(instancedAttributes);
        if (it != m_instancedVariants.end())
        {
            return it->second;
        }

        auto shaderInfo = shaderProvider.Get(m_vertexSource, m_fragmentSource, instancedAttributes);

        auto vertexShader = CreateShader(shaderInfo, shaderInfo->VertexBytes);
        auto fragmentShader = CreateShader(shaderInfo, shaderInfo->FragmentBytes);
        bgfx::ProgramHandle handle = bgfx::createProgram(vertexShader, fragmentShader, true);

        m_instancedVariants.emplace(instancedAttributes, handle);
        return handle;
    }

    void Program::Dispose()
    {
        // Async shader initialization and command-stream deletion run on different threads.
        std::lock_guard<std::mutex> lock{m_initializationMutex};
        m_disposed.store(true);
        const bool sameDevice = m_deviceID == m_deviceContext.GetDeviceId();

        if (bgfx::isValid(m_handle))
        {
            if (sameDevice)
            {
                bgfx::destroy(m_handle);
            }

            m_handle = BGFX_INVALID_HANDLE;
        }

        for (auto& [key, handle] : m_instancedVariants)
        {
            if (sameDevice && bgfx::isValid(handle))
            {
                bgfx::destroy(handle);
            }
        }
        m_instancedVariants.clear();

        m_uniforms.clear();
        m_uniformNameToIndex.clear();
        m_uniformInfos.clear();
        m_samplerUniforms.clear();
        m_samplerStateUniforms.clear();
        m_vertexAttributeLocations.clear();
        m_builtInInstanceDataSlots.clear();
        m_transformFeedbackParams = nullptr;
        m_transformFeedbackInputLayout = nullptr;
        m_transformFeedbackInputCount = 0;
    }

    void Program::SetUniform(bgfx::UniformHandle handle, gsl::span<const float> data, size_t elementLength)
    {
        UniformValue& value = m_uniforms[handle.idx];

        const auto itUniformInfo{m_uniformInfos.find(handle.idx)};

        if (itUniformInfo != m_uniformInfos.end())
        {
            elementLength = std::min(itUniformInfo->second.MaxElementLength, elementLength);
        }

        value.Data.assign(data.begin(), data.end());

        // bgfx reads a type-dependent number of floats per array element from uniform data.
        assert((itUniformInfo == m_uniformInfos.end() || [&]() {
            constexpr size_t VECTOR_COMPONENT_COUNT = 4;
            constexpr size_t MATRIX3_DIMENSION = 3;
            constexpr size_t MATRIX4_DIMENSION = 4;
            size_t floatsPerElement{};
            switch (itUniformInfo->second.Type)
            {
                case bgfx::UniformType::Vec4:
                    floatsPerElement = VECTOR_COMPONENT_COUNT;
                    break;
                case bgfx::UniformType::Mat3:
                    floatsPerElement = MATRIX3_DIMENSION * MATRIX3_DIMENSION;
                    break;
                case bgfx::UniformType::Mat4:
                    floatsPerElement = MATRIX4_DIMENSION * MATRIX4_DIMENSION;
                    break;
                default:
                    return false;
            }
            return value.Data.size() == floatsPerElement * elementLength;
        }()));

        value.ElementLength = static_cast<uint16_t>(elementLength);
    }

    const UniformInfo* Program::GetUniformInfo(const std::string& name) const
    {
        const auto itUniformIndex = m_uniformNameToIndex.find(name);
        if (itUniformIndex == m_uniformNameToIndex.end())
        {
            return nullptr;
        }

        const auto itUniformInfo = m_uniformInfos.find(itUniformIndex->second);
        if (itUniformInfo == m_uniformInfos.end())
        {
            return nullptr;
        }

        return &itUniformInfo->second;
    }
}
