#!/usr/bin/env python3
"""
Surgical patches applied to anonymix007/dxvk (branch: umd) for Adreno 740 WDDM D3D11 UMD:
  1. Add DXGI_FORMAT_P010 and DXGI_FORMAT_P016 to D3D11VideoProcessorView::IsYCbCrFormat()
     so 10-bit HDR HEVC Main10 / VP9 Profile 2 / AV1 10-bit hardware decode surfaces use
     DXVK's GPU YCbCr->RGB color matrix instead of being treated as raw RGB.
  2. External KMD-managed VkImage import in D3D11CommonTexture:
     - Honor A740_DXVK_IMPORT_LINEAR (0x40000000) -> VK_IMAGE_TILING_LINEAR
     - Honor A740_DXVK_IMPORT_OPENED (0x20000000) -> initialLayout = VK_IMAGE_LAYOUT_GENERAL
       so consumer processes (e.g. dwm.exe) never discard producer-written shared atlases
       via UNDEFINED -> GENERAL transitions
     - Keep imageInfo.shared = true and imageInfo.layout = VK_IMAGE_LAYOUT_GENERAL while
       setting sharing.mode = None (skipping duplicate ExportImageInfo / DxvkKeyedMutex)
     - Skip redundant CheckImageSupport throw for already-created external VkImages
  3. Default dxvk.tilerMode (preferRenderPassOps / GpRenderPassSecondaryCmd) to false on
     Mesa Turnip while preserving preferCachedMemory = true and DXVK_CONFIG override,
     avoiding secondary-command-buffer renderArea trimming & hoisted clear glitches on
     Direct2D/WinUI partial-rect virtual surface atlases.
  4. Fix upstream dxbc-spirv eMinF10 handling in SignatureEntry::getScalarType() and
     ir_utils/ir_disasm: normalize eMinF10 (min2_8f, used by Windows Direct2D d2d1.dll
     ISG1/OSG1 signatures) to eF32 alongside eMinF16 so LowerMin16Pass never emits
     illegal 16-bit OpTypeFloat(16) Input/Output variables without StorageInputOutput16
     on GPUs with shaderFloat16=1 and storageInputOutput16=0 (such as Mesa Turnip).
"""
import sys
from pathlib import Path


def replace_once(path: Path, old: str, new: str, label: str) -> None:
    text = path.read_text(encoding="utf-8")
    if new in text:
        print(f"  [already applied] {label}")
        return
    if old not in text:
        raise RuntimeError(f"Patch anchor not found for: {label} in {path}")
    path.write_text(text.replace(old, new, 1), encoding="utf-8")
    print(f"  [ok] {label}")


def main() -> None:
    if len(sys.argv) != 2:
        raise SystemExit(f"Usage: {sys.argv[0]} <dxvk-root>")
    root = Path(sys.argv[1])

    # 1. Enable GPU YCbCr -> RGB matrix for 10-bit P010 / 16-bit P016 video surfaces
    replace_once(
        root / "src/d3d11/d3d11_video.cpp",
        "  bool D3D11VideoProcessorView::IsYCbCrFormat(DXGI_FORMAT Format) {\n"
        "    static const std::array<DXGI_FORMAT, 3> s_formats = {{\n"
        "      DXGI_FORMAT_NV12,\n"
        "      DXGI_FORMAT_YUY2,\n"
        "      DXGI_FORMAT_AYUV,\n"
        "    }};\n",
        "  bool D3D11VideoProcessorView::IsYCbCrFormat(DXGI_FORMAT Format) {\n"
        "    static const std::array<DXGI_FORMAT, 5> s_formats = {{\n"
        "      DXGI_FORMAT_NV12,\n"
        "      DXGI_FORMAT_P010,\n"
        "      DXGI_FORMAT_P016,\n"
        "      DXGI_FORMAT_YUY2,\n"
        "      DXGI_FORMAT_AYUV,\n"
        "    }};\n",
        "d3d11_video.cpp: treat P010 & P016 as YCbCr in GPU VideoProcessor",
    )

    # 2a. External VkImage tiling / initialLayout / sharing handling in D3D11CommonTexture
    replace_once(
        root / "src/d3d11/d3d11_texture.cpp",
        "  : m_interface(pInterface), m_device(pDevice), m_dimension(Dimension), m_desc(*pDesc),\n"
        "    m_11on12(p11on12Info ? *p11on12Info : D3D11_ON_12_RESOURCE_INFO()), m_dxgiUsage(DxgiUsage) {\n",
        "  : m_interface(pInterface), m_device(pDevice), m_dimension(Dimension), m_desc(*pDesc),\n"
        "    m_11on12(p11on12Info ? *p11on12Info : D3D11_ON_12_RESOURCE_INFO()),\n"
        "    m_dxgiUsage(DxgiUsage & ~0x60000000u) {\n",
        "d3d11_texture.cpp: mask Adreno740 import hint bits out of m_dxgiUsage",
    )

    replace_once(
        root / "src/d3d11/d3d11_texture.cpp",
        "    imageInfo.tiling          = VK_IMAGE_TILING_OPTIMAL;\n"
        "    imageInfo.layout          = VK_IMAGE_LAYOUT_GENERAL;\n"
        "    imageInfo.initialLayout   = VK_IMAGE_LAYOUT_UNDEFINED;\n"
        "    imageInfo.shared          = vkImage != VK_NULL_HANDLE;\n"
        "\n"
        "    // Normalise hSharedhandle to INVALID_HANDLE_VALUE to allow passing in nullptr\n"
        "    if (hSharedHandle == nullptr)\n"
        "      hSharedHandle = INVALID_HANDLE_VALUE;\n"
        "\n"
        "    const auto sharingFlags = D3D11_RESOURCE_MISC_SHARED|D3D11_RESOURCE_MISC_SHARED_NTHANDLE|D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;\n"
        "\n"
        "    if (m_desc.MiscFlags & sharingFlags) {\n",
        "    const bool extLinear = (vkImage != VK_NULL_HANDLE) && ((DxgiUsage & 0x40000000u) != 0u);\n"
        "    const bool extOpened = (vkImage != VK_NULL_HANDLE) && ((DxgiUsage & 0x20000000u) != 0u);\n"
        "    imageInfo.tiling          = extLinear ? VK_IMAGE_TILING_LINEAR : VK_IMAGE_TILING_OPTIMAL;\n"
        "    imageInfo.layout          = VK_IMAGE_LAYOUT_GENERAL;\n"
        "    imageInfo.initialLayout   = extOpened ? VK_IMAGE_LAYOUT_GENERAL : VK_IMAGE_LAYOUT_UNDEFINED;\n"
        "    imageInfo.shared          = vkImage != VK_NULL_HANDLE;\n"
        "\n"
        "    // Normalise hSharedhandle to INVALID_HANDLE_VALUE to allow passing in nullptr\n"
        "    if (hSharedHandle == nullptr)\n"
        "      hSharedHandle = INVALID_HANDLE_VALUE;\n"
        "\n"
        "    const auto sharingFlags = D3D11_RESOURCE_MISC_SHARED|D3D11_RESOURCE_MISC_SHARED_NTHANDLE|D3D11_RESOURCE_MISC_SHARED_KEYEDMUTEX;\n"
        "\n"
        "    if (vkImage == VK_NULL_HANDLE && (m_desc.MiscFlags & sharingFlags)) {\n",
        "d3d11_texture.cpp: preserve tiling & GENERAL initialLayout on external KMD VkImage",
    )

    replace_once(
        root / "src/d3d11/d3d11_texture.cpp",
        "    // Some image formats (i.e. the R32G32B32 ones) are\n"
        "    // only supported with linear tiling on most GPUs\n"
        "    if (!CheckImageSupport(&imageInfo, VK_IMAGE_TILING_OPTIMAL))\n"
        "      imageInfo.tiling = VK_IMAGE_TILING_LINEAR;\n",
        "    // Some image formats (i.e. the R32G32B32 ones) are\n"
        "    // only supported with linear tiling on most GPUs\n"
        "    if (vkImage == VK_NULL_HANDLE && !CheckImageSupport(&imageInfo, VK_IMAGE_TILING_OPTIMAL))\n"
        "      imageInfo.tiling = VK_IMAGE_TILING_LINEAR;\n",
        "d3d11_texture.cpp: do not override external VkImage tiling",
    )

    replace_once(
        root / "src/d3d11/d3d11_texture.cpp",
        "    // We must keep LINEAR images in GENERAL layout, but we\n"
        "    // can choose a better layout for the image based on how\n"
        "    // it is going to be used by the game.\n"
        "    if (imageInfo.tiling == VK_IMAGE_TILING_OPTIMAL && !isMultiPlane && imageInfo.sharing.mode == DxvkSharedHandleMode::None)\n"
        "      imageInfo.layout = OptimizeLayout(imageInfo.usage);\n"
        "\n"
        "    // Check if we can actually create the image\n"
        "    if (!CheckImageSupport(&imageInfo, imageInfo.tiling)) {\n",
        "    // We must keep LINEAR and shared/external images in GENERAL layout, but we\n"
        "    // can choose a better layout for private OPTIMAL images.\n"
        "    if (imageInfo.tiling == VK_IMAGE_TILING_OPTIMAL && !isMultiPlane && !imageInfo.shared && imageInfo.sharing.mode == DxvkSharedHandleMode::None)\n"
        "      imageInfo.layout = OptimizeLayout(imageInfo.usage);\n"
        "\n"
        "    // Check if we can actually create the image (external VkImage is already created)\n"
        "    if (vkImage == VK_NULL_HANDLE && !CheckImageSupport(&imageInfo, imageInfo.tiling)) {\n",
        "d3d11_texture.cpp: keep shared external images in GENERAL and skip redundant support throw",
    )

    # 3. Disable GpRenderPassSecondaryCmd (preferRenderPassOps) by default on Turnip while
    #    preserving preferCachedMemory for UMA and allowing DXVK_CONFIG="dxvk.tilerMode = True".
    replace_once(
        root / "src/dxvk/dxvk_device.cpp",
        "    bool tilerMode = m_adapter->matchesDriver(VK_DRIVER_ID_MESA_TURNIP)\n"
        "                  || m_adapter->matchesDriver(VK_DRIVER_ID_QUALCOMM_PROPRIETARY)\n",
        "    bool isTurnip = m_adapter->matchesDriver(VK_DRIVER_ID_MESA_TURNIP);\n"
        "    bool tilerMode = m_adapter->matchesDriver(VK_DRIVER_ID_QUALCOMM_PROPRIETARY)\n",
        "dxvk_device.cpp: default tilerMode off on Turnip for D2D/WinUI render-pass stability",
    )

    replace_once(
        root / "src/dxvk/dxvk_device.cpp",
        "    applyTristate(tilerMode, m_options.tilerMode);\n"
        "    hints.preferRenderPassOps = tilerMode;\n"
        "    hints.preferCachedMemory = tilerMode;\n",
        "    applyTristate(tilerMode, m_options.tilerMode);\n"
        "    hints.preferRenderPassOps = tilerMode;\n"
        "    hints.preferCachedMemory = tilerMode || isTurnip;\n",
        "dxvk_device.cpp: keep preferCachedMemory enabled on Turnip UMA",
    )

    # 4. Normalize eMinF10 alongside eMinF16 in dxbc-spirv signature & IR utilities so
    #    Direct2D min2_8f stage I/O never lowers to illegal 16-bit Input/Output variables
    #    without VK_KHR_16bit_storage storageInputOutput16.
    replace_once(
        root / "subprojects/dxbc-spirv/dxbc/dxbc_signature.h",
        "      case ir::ScalarType::eMinU16: return ir::ScalarType::eU32;\n"
        "      case ir::ScalarType::eMinF16: return ir::ScalarType::eF32;\n"
        "      default: return m_scalarType;\n",
        "      case ir::ScalarType::eMinU16: return ir::ScalarType::eU32;\n"
        "      case ir::ScalarType::eMinF16:\n"
        "      case ir::ScalarType::eMinF10: return ir::ScalarType::eF32;\n"
        "      default: return m_scalarType;\n",
        "dxbc_signature.h: normalize eMinF10 stage I/O signature type to eF32",
    )

    replace_once(
        root / "subprojects/dxbc-spirv/ir/ir_utils.cpp",
        "    case ScalarType::eF16:\n"
        "    case ScalarType::eF32:\n"
        "    case ScalarType::eMinF16:\n"
        "      return ScalarType::eF32;\n",
        "    case ScalarType::eF16:\n"
        "    case ScalarType::eF32:\n"
        "    case ScalarType::eMinF16:\n"
        "    case ScalarType::eMinF10:\n"
        "      return ScalarType::eF32;\n",
        "ir_utils.cpp: normalize eMinF10 in normalizeTypeForConsume",
    )

    replace_once(
        root / "subprojects/dxbc-spirv/ir/ir_utils.cpp",
        "        case ScalarType::eF16:\n"
        "          return normalizeConstantLiteral<float16_t>(src);\n"
        "        case ScalarType::eMinF16:\n"
        "        case ScalarType::eF32:\n"
        "          return normalizeConstantLiteral<float>(src);\n",
        "        case ScalarType::eF16:\n"
        "          return normalizeConstantLiteral<float16_t>(src);\n"
        "        case ScalarType::eMinF16:\n"
        "        case ScalarType::eMinF10:\n"
        "        case ScalarType::eF32:\n"
        "          return normalizeConstantLiteral<float>(src);\n",
        "ir_utils.cpp: handle eMinF10 source constant literal",
    )

    replace_once(
        root / "subprojects/dxbc-spirv/ir/ir_utils.cpp",
        "        case ScalarType::eF16:\n"
        "          return Operand(float16_t(normalizedFloat));\n"
        "        case ScalarType::eMinF16:\n"
        "        case ScalarType::eF32:\n"
        "          return Operand(float(normalizedFloat));\n",
        "        case ScalarType::eF16:\n"
        "          return Operand(float16_t(normalizedFloat));\n"
        "        case ScalarType::eMinF16:\n"
        "        case ScalarType::eMinF10:\n"
        "        case ScalarType::eF32:\n"
        "          return Operand(float(normalizedFloat));\n",
        "ir_utils.cpp: handle eMinF10 destination constant literal",
    )

    replace_once(
        root / "subprojects/dxbc-spirv/ir/ir_utils.h",
        "      case ScalarType::eF16:  return Operand(util::float16_t(value));\n"
        "      case ScalarType::eMinF16:\n"
        "      case ScalarType::eF32:  return Operand(float(value));\n",
        "      case ScalarType::eF16:  return Operand(util::float16_t(value));\n"
        "      case ScalarType::eMinF16:\n"
        "      case ScalarType::eMinF10:\n"
        "      case ScalarType::eF32:  return Operand(float(value));\n",
        "ir_utils.h: handle eMinF10 in makeTypedConstant",
    )

    replace_once(
        root / "subprojects/dxbc-spirv/ir/ir_disasm.cpp",
        "      case ScalarType::eF16: stream << float(float16_t(operand)); return;\n"
        "      case ScalarType::eMinF16:\n"
        "      case ScalarType::eF32: stream << float(operand); return;\n",
        "      case ScalarType::eF16: stream << float(float16_t(operand)); return;\n"
        "      case ScalarType::eMinF16:\n"
        "      case ScalarType::eMinF10:\n"
        "      case ScalarType::eF32: stream << float(operand); return;\n",
        "ir_disasm.cpp: handle eMinF10 constant disassembly",
    )

    # 5. Emulate D3D11.1 Target-Independent Rasterization (TIR) SV_Coverage bitmask expansion
    #    when ForcedSampleCount exceeds actual Vulkan rasterizationSamples on GPUs without
    #    mixed attachment samples / 16x MSAA (fixes Direct2D semi-transparent AA strokes and
    #    Windows 11 Control Center icons rendering at 1/16 opacity).
    replace_once(
        root / "src/d3d11/d3d11_shader.h",
        "  /** Specialization constants */\n"
        "  struct D3D11SpecData {\n"
        "    uint32_t sampleCount = 0u;\n"
        "  };\n",
        "  /** Specialization constants */\n"
        "  struct D3D11SpecData {\n"
        "    uint32_t sampleCount = 0u;\n"
        "    uint32_t forcedCoverageMask = 0u;\n"
        "  };\n",
        "d3d11_shader.h: add forcedCoverageMask spec constant for TIR SV_Coverage emulation",
    )

    replace_once(
        root / "src/d3d11/d3d11_shader.cpp",
        "          case ir::BuiltIn::eSampleCount: {\n"
        "            dxbc_spv_assert(specSampleCount);\n"
        "            rewriteBuiltIn(builder, inputDef, specSampleCount);\n"
        "          } break;\n",
        "          case ir::BuiltIn::eSampleCount: {\n"
        "            dxbc_spv_assert(specSampleCount);\n"
        "            rewriteBuiltIn(builder, inputDef, specSampleCount);\n"
        "          } break;\n"
        "\n"
        "          case ir::BuiltIn::eSampleMask: {\n"
        "            if (shaderStage == ir::ShaderStage::ePixel) {\n"
        "              ir::SsaDef specCoverageMask = builder.add(ir::Op::DclSpecConstant(\n"
        "                ir::ScalarType::eU32, entryPoint, 1u, 0u));\n"
        "              builder.add(ir::Op::DebugName(specCoverageMask, \"vTirCoverageMask\"));\n"
        "              expandSampleMaskBuiltIn(builder, inputDef, specCoverageMask);\n"
        "            }\n"
        "          } break;\n",
        "d3d11_shader.cpp: expand pixel shader SV_Coverage under TIR emulation spec constant",
    )

    replace_once(
        root / "src/d3d11/d3d11_shader.cpp",
        "    static void rewriteBuiltIn(dxbc_spv::ir::Builder& builder, dxbc_spv::ir::SsaDef oldDef, dxbc_spv::ir::SsaDef newDef) {\n",
        "    static void expandSampleMaskBuiltIn(dxbc_spv::ir::Builder& builder, dxbc_spv::ir::SsaDef inputDef, dxbc_spv::ir::SsaDef specMaskDef) {\n"
        "      using namespace dxbc_spv;\n"
        "\n"
        "      small_vector<ir::SsaDef, 32u> uses;\n"
        "      builder.getUses(inputDef, uses);\n"
        "\n"
        "      for (auto use : uses) {\n"
        "        const auto& useOp = builder.getOp(use);\n"
        "\n"
        "        if (useOp.getOpCode() == ir::OpCode::eInputLoad) {\n"
        "          auto loadCopy = useOp;\n"
        "          auto rawDef = builder.addBefore(use, std::move(loadCopy));\n"
        "          auto zeroDef = builder.makeConstant(0u);\n"
        "          auto hasMask = builder.addBefore(use, ir::Op::INe(ir::ScalarType::eBool, specMaskDef, zeroDef));\n"
        "          auto isCovered = builder.addBefore(use, ir::Op::INe(ir::ScalarType::eBool, rawDef, zeroDef));\n"
        "          auto expanded = builder.addBefore(use, ir::Op::Select(ir::ScalarType::eU32, isCovered, specMaskDef, zeroDef));\n"
        "          builder.rewriteOp(use, ir::Op::Select(ir::ScalarType::eU32, hasMask, expanded, rawDef));\n"
        "        }\n"
        "      }\n"
        "    }\n"
        "\n"
        "    static void rewriteBuiltIn(dxbc_spv::ir::Builder& builder, dxbc_spv::ir::SsaDef oldDef, dxbc_spv::ir::SsaDef newDef) {\n",
        "d3d11_shader.cpp: add expandSampleMaskBuiltIn helper",
    )

    replace_once(
        root / "src/d3d11/d3d11_context.cpp",
        "  template<typename ContextType>\n"
        "  void D3D11CommonContext<ContextType>::ApplyRasterizerSampleCount() {\n"
        "    D3D11SpecData specData = {};\n"
        "    specData.sampleCount = m_state.om.sampleCount;\n"
        "\n"
        "    if (unlikely(!specData.sampleCount)) {\n"
        "      specData.sampleCount = m_state.rs.state\n"
        "        ? m_state.rs.state->Desc().ForcedSampleCount\n"
        "        : 0u;\n"
        "\n"
        "      if (!specData.sampleCount)\n"
        "        specData.sampleCount = 1u;\n"
        "    }\n"
        "\n"
        "    EmitCs([\n"
        "      cSpecData = specData\n"
        "    ] (DxvkContext* ctx) {\n"
        "      ctx->setSpecConstants(VK_PIPELINE_BIND_POINT_GRAPHICS,\n"
        "        0u, sizeof(cSpecData), &cSpecData);\n"
        "    });\n"
        "  }\n",
        "  template<typename ContextType>\n"
        "  void D3D11CommonContext<ContextType>::ApplyRasterizerSampleCount() {\n"
        "    D3D11SpecData specData = {};\n"
        "    uint32_t forcedSampleCount = m_state.rs.state\n"
        "      ? m_state.rs.state->Desc().ForcedSampleCount\n"
        "      : 0u;\n"
        "    specData.sampleCount = m_state.om.sampleCount;\n"
        "\n"
        "    if (unlikely(!specData.sampleCount)) {\n"
        "      specData.sampleCount = forcedSampleCount ? forcedSampleCount : 1u;\n"
        "    }\n"
        "\n"
        "    if (unlikely(forcedSampleCount > 1u && forcedSampleCount <= 32u)) {\n"
        "      const auto& dxvkDev = m_parent->GetDXVKDevice();\n"
        "      bool hasMixed = dxvkDev->features().amdMixedAttachmentSamples\n"
        "                   || dxvkDev->features().nvFramebufferMixedSamples;\n"
        "      uint32_t actualSamples = m_state.om.sampleCount;\n"
        "      if (!actualSamples || (hasMixed && forcedSampleCount > actualSamples)) {\n"
        "        VkSampleCountFlags supported = dxvkDev->properties().core.properties.limits.framebufferNoAttachmentsSampleCounts;\n"
        "        uint32_t clamped = forcedSampleCount;\n"
        "        while (clamped > 1u && !(supported & clamped))\n"
        "          clamped >>= 1u;\n"
        "        actualSamples = clamped;\n"
        "      }\n"
        "      if (actualSamples == 1u && forcedSampleCount > 1u) {\n"
        "        specData.forcedCoverageMask = (forcedSampleCount >= 32u)\n"
        "          ? 0xffffffffu\n"
        "          : ((1u << forcedSampleCount) - 1u);\n"
        "      }\n"
        "    }\n"
        "\n"
        "    EmitCs([\n"
        "      cSpecData = specData\n"
        "    ] (DxvkContext* ctx) {\n"
        "      ctx->setSpecConstants(VK_PIPELINE_BIND_POINT_GRAPHICS,\n"
        "        0u, sizeof(cSpecData) / sizeof(uint32_t), &cSpecData);\n"
        "    });\n"
        "  }\n",
        "d3d11_context.cpp: populate forcedCoverageMask spec constant for emulated TIR",
    )

    # 6. Prevent self-deadlocks in DxvkSubmissionQueue and hung fence waiters in DxvkFence
    #    when the WDDM adapter stops/restarts (Disable-PnpDevice / TDR) and Turnip returns
    #    VK_ERROR_UNKNOWN or VK_ERROR_DEVICE_LOST from vkWaitSemaphores / vkQueueSubmit.
    replace_once(
        root / "src/dxvk/dxvk_queue.cpp",
        "      // On success, pass it on to the queue thread\n"
        "      { std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "\n"
        "        bool doForward = (status == VK_SUCCESS) ||\n"
        "          (entry.present.presenter && status != VK_ERROR_DEVICE_LOST);\n"
        "\n"
        "        if (doForward) {\n"
        "          m_finishQueue.push(std::move(entry));\n"
        "        } else {\n"
        "          Logger::err(str::format(\"DxvkSubmissionQueue: Command submission failed: \", status));\n"
        "          m_lastError = status;\n"
        "\n"
        "          if (status != VK_ERROR_DEVICE_LOST)\n"
        "            m_device->waitForIdle();\n"
        "        }\n"
        "\n"
        "        m_submitQueue.pop();\n"
        "        m_submitCond.notify_all();\n"
        "      }\n",
        "      // On success, pass it on to the queue thread\n"
        "      bool doForward = (status == VK_SUCCESS) ||\n"
        "        (entry.present.presenter && status != VK_ERROR_DEVICE_LOST);\n"
        "\n"
        "      { std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "\n"
        "        if (doForward) {\n"
        "          m_finishQueue.push(std::move(entry));\n"
        "        } else {\n"
        "          Logger::err(str::format(\"DxvkSubmissionQueue: Command submission failed: \", status));\n"
        "          // Never call m_device->waitForIdle() while holding m_mutex (self-deadlock).\n"
        "          // Treat any fatal submission error as device lost so WDDM D3D11 UMD recovers.\n"
        "          m_lastError = VK_ERROR_DEVICE_LOST;\n"
        "        }\n"
        "\n"
        "        m_submitQueue.pop();\n"
        "        m_submitCond.notify_all();\n"
        "      }\n"
        "\n"
        "      if (!doForward && entry.submit.cmdList != nullptr) {\n"
        "        entry.submit.cmdList->notifyObjects();\n"
        "        entry.submit.cmdList->reset();\n"
        "        m_device->recycleCommandList(entry.submit.cmdList);\n"
        "      }\n",
        "dxvk_queue.cpp: avoid submitCmdLists waitForIdle self-deadlock and notify dropped cmdLists",
    )

    replace_once(
        root / "src/dxvk/dxvk_queue.cpp",
        "        if (status != VK_SUCCESS) {\n"
        "          m_lastError = status;\n"
        "\n"
        "          if (status != VK_ERROR_DEVICE_LOST)\n"
        "            m_device->waitForIdle();\n"
        "        }\n",
        "        if (status != VK_SUCCESS) {\n"
        "          // Never call m_device->waitForIdle() inside finishCmdLists(): m_finishQueue\n"
        "          // still holds this entry until popped below, so waitForIdle() unconditionally\n"
        "          // self-deadlocks when vkWaitSemaphores returns VK_ERROR_UNKNOWN on adapter stop.\n"
        "          m_lastError = VK_ERROR_DEVICE_LOST;\n"
        "        }\n",
        "dxvk_queue.cpp: avoid finishCmdLists waitForIdle self-deadlock on VK_ERROR_UNKNOWN",
    )

    replace_once(
        root / "src/dxvk/dxvk_fence.h",
        "    bool                            m_running    = false;\n",
        "    bool                            m_running    = false;\n"
        "    bool                            m_lost       = false;\n",
        "dxvk_fence.h: track device-lost fence state",
    )

    replace_once(
        root / "src/dxvk/dxvk_fence.cpp",
        "  void DxvkFence::enqueueWait(uint64_t value, DxvkFenceEvent&& event) {\n"
        "    if (value > getValue()) {\n"
        "      std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      m_queue.emplace(value, std::move(event));\n",
        "  void DxvkFence::enqueueWait(uint64_t value, DxvkFenceEvent&& event) {\n"
        "    if (value > getValue()) {\n"
        "      std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      if (m_lost) {\n"
        "        lock.unlock();\n"
        "        event();\n"
        "        return;\n"
        "      }\n"
        "      m_queue.emplace(value, std::move(event));\n",
        "dxvk_fence.cpp: immediately signal enqueueWait once fence is lost",
    )

    replace_once(
        root / "src/dxvk/dxvk_fence.cpp",
        "      if (vr != VK_SUCCESS) {\n"
        "        Logger::err(str::format(\"Failed to query semaphore value: \", vr));\n"
        "        return;\n"
        "      }\n",
        "      if (vr != VK_SUCCESS) {\n"
        "        Logger::err(str::format(\"Failed to query semaphore value: \", vr));\n"
        "        m_lost = true;\n"
        "        while (!m_queue.empty()) {\n"
        "          m_queue.top().event();\n"
        "          m_queue.pop();\n"
        "        }\n"
        "        return;\n"
        "      }\n",
        "dxvk_fence.cpp: drain queued waiters when vkGetSemaphoreCounterValue fails",
    )

    replace_once(
        root / "src/dxvk/dxvk_fence.cpp",
        "      if (vr != VK_SUCCESS && vr != VK_TIMEOUT) {\n"
        "        Logger::err(str::format(\"Failed to wait for semaphore: \", vr));\n"
        "        return;\n"
        "      }\n",
        "      if (vr != VK_SUCCESS && vr != VK_TIMEOUT) {\n"
        "        Logger::err(str::format(\"Failed to wait for semaphore: \", vr));\n"
        "        lock.lock();\n"
        "        m_lost = true;\n"
        "        while (!m_queue.empty()) {\n"
        "          m_queue.top().event();\n"
        "          m_queue.pop();\n"
        "        }\n"
        "        return;\n"
        "      }\n",
        "dxvk_fence.cpp: drain queued waiters when vkWaitSemaphores fails",
    )

    replace_once(
        root / "src/dxvk/dxvk_fence.cpp",
        "  uint64_t DxvkFence::getValue() {\n"
        "    uint64_t value = 0;\n"
        "    VkResult vr = m_vkd->vkGetSemaphoreCounterValue(m_vkd->device(), m_semaphore, &value);\n"
        "    if (vr != VK_SUCCESS) {\n"
        "      Logger::err(str::format(\"Failed to query semaphore value: \", vr));\n"
        "    }\n"
        "    return value;\n"
        "  }\n",
        "  uint64_t DxvkFence::getValue() {\n"
        "    uint64_t value = 0;\n"
        "    VkResult vr = m_vkd->vkGetSemaphoreCounterValue(m_vkd->device(), m_semaphore, &value);\n"
        "    if (vr != VK_SUCCESS) {\n"
        "      Logger::err(str::format(\"Failed to query semaphore value: \", vr));\n"
        "      return ~0ull;\n"
        "    }\n"
        "    return value;\n"
        "  }\n",
        "dxvk_fence.cpp: return UINT64_MAX on failed semaphore query per D3D11Fence spec",
    )

    # 7. Prevent permanent UI thread deadlocks (ShellHost / DComp / XAML / Taskmgr)
    #    when a WDDM TDR or adapter restart causes DxvkCsThread::threadFunc() to
    #    catch a DxvkError and exit: mark device lost, clear pending chunks, and
    #    wake all current/future synchronize()/injectChunk() waiters immediately.
    replace_once(
        root / "src/util/sync/sync_signal.h",
        "    void signal(uint64_t value) {\n"
        "      std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      m_value.store(value, std::memory_order_release);\n"
        "      m_cond.notify_all();\n"
        "    }\n"
        "    \n"
        "    void wait(uint64_t value) {\n"
        "      if (value <= m_value.load(std::memory_order_acquire))\n"
        "        return;\n"
        "\n"
        "      std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      m_cond.wait(lock, [this, value] {\n"
        "        return value <= m_value.load(std::memory_order_acquire);\n"
        "      });\n"
        "    }\n",
        "    void signal(uint64_t value) {\n"
        "      std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      if (value > m_value.load(std::memory_order_acquire))\n"
        "        m_value.store(value, std::memory_order_release);\n"
        "      m_cond.notify_all();\n"
        "    }\n"
        "    \n"
        "    void wait(uint64_t value) {\n"
        "      if (value <= m_value.load(std::memory_order_acquire))\n"
        "        return;\n"
        "\n"
        "      std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      m_cond.wait(lock, [this, value] {\n"
        "        return value <= m_value.load(std::memory_order_acquire);\n"
        "      });\n"
        "    }\n"
        "\n"
        "    bool waitFor(uint64_t value, uint32_t timeoutMs) {\n"
        "      if (value <= m_value.load(std::memory_order_acquire))\n"
        "        return true;\n"
        "\n"
        "      std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      return m_cond.wait_for(lock, std::chrono::milliseconds(timeoutMs), [this, value] {\n"
        "        return value <= m_value.load(std::memory_order_acquire);\n"
        "      });\n"
        "    }\n",
        "sync_signal.h: monotonic Fence::signal and timed waitFor helper",
    )

    replace_once(
        root / "src/dxvk/dxvk_queue.h",
        "    VkResult getLastError() const {\n"
        "      return m_lastError.load();\n"
        "    }\n",
        "    VkResult getLastError() const {\n"
        "      return m_lastError.load();\n"
        "    }\n"
        "\n"
        "    void markDeviceLost() {\n"
        "      m_lastError.store(VK_ERROR_DEVICE_LOST);\n"
        "      m_submitTimeline.signal(~0ull);\n"
        "      std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      m_submitCond.notify_all();\n"
        "      m_finishCond.notify_all();\n"
        "    }\n",
        "dxvk_queue.h: markDeviceLost unblocks submitTimeline and finish/submit conds",
    )

    replace_once(
        root / "src/dxvk/dxvk_queue.h",
        "    template<typename Pred>\n"
        "    void synchronizeUntil(const Pred& pred) {\n"
        "      std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      m_finishCond.wait(lock, pred);\n"
        "    }\n",
        "    template<typename Pred>\n"
        "    void synchronizeUntil(const Pred& pred) {\n"
        "      std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      m_finishCond.wait(lock, [this, &pred] {\n"
        "        return m_lastError.load() != VK_SUCCESS || pred();\n"
        "      });\n"
        "    }\n",
        "dxvk_queue.h: unblock synchronizeUntil on device lost",
    )

    replace_once(
        root / "src/dxvk/dxvk_queue.cpp",
        "    m_finishCond.wait(lock, [this] {\n"
        "      return m_submitQueue.size() + m_finishQueue.size() <= MaxNumQueuedCommandBuffers;\n"
        "    });\n",
        "    m_finishCond.wait(lock, [this] {\n"
        "      return m_lastError.load() != VK_SUCCESS ||\n"
        "             m_submitQueue.size() + m_finishQueue.size() <= MaxNumQueuedCommandBuffers;\n"
        "    });\n",
        "dxvk_queue.cpp: unblock submit() throttle wait on device lost",
    )

    replace_once(
        root / "src/dxvk/dxvk_queue.cpp",
        "  void DxvkSubmissionQueue::synchronizeSubmission(uint64_t submissionId) {\n"
        "    m_submitTimeline.wait(submissionId);\n"
        "  }\n",
        "  void DxvkSubmissionQueue::synchronizeSubmission(uint64_t submissionId) {\n"
        "    if (m_lastError.load() != VK_SUCCESS)\n"
        "      return;\n"
        "    m_submitTimeline.wait(submissionId);\n"
        "  }\n",
        "dxvk_queue.cpp: skip synchronizeSubmission wait when device is already lost",
    )

    replace_once(
        root / "src/dxvk/dxvk_queue.cpp",
        "          m_lastError = VK_ERROR_DEVICE_LOST;\n"
        "        }\n"
        "\n"
        "        m_submitQueue.pop();\n"
        "        m_submitCond.notify_all();\n",
        "          m_lastError = VK_ERROR_DEVICE_LOST;\n"
        "          m_submitTimeline.signal(~0ull);\n"
        "          m_finishCond.notify_all();\n"
        "        }\n"
        "\n"
        "        m_submitQueue.pop();\n"
        "        m_submitCond.notify_all();\n",
        "dxvk_queue.cpp: signal submitTimeline UINT64_MAX on submitCmdLists failure",
    )

    replace_once(
        root / "src/dxvk/dxvk_queue.cpp",
        "          m_lastError = VK_ERROR_DEVICE_LOST;\n"
        "        }\n"
        "      } else if (entry.present.presenter != nullptr) {\n",
        "          m_lastError = VK_ERROR_DEVICE_LOST;\n"
        "          m_submitTimeline.signal(~0ull);\n"
        "        }\n"
        "      } else if (entry.present.presenter != nullptr) {\n",
        "dxvk_queue.cpp: signal submitTimeline UINT64_MAX on finishCmdLists failure",
    )

    replace_once(
        root / "src/dxvk/dxvk_device.cpp",
        "  void DxvkDevice::waitForFence(sync::Fence& fence, uint64_t value) {\n"
        "    if (fence.value() >= value)\n"
        "      return;\n"
        "\n"
        "    auto t0 = dxvk::high_resolution_clock::now();\n"
        "\n"
        "    fence.wait(value);\n",
        "  void DxvkDevice::waitForFence(sync::Fence& fence, uint64_t value) {\n"
        "    if (fence.value() >= value || getDeviceStatus() != VK_SUCCESS)\n"
        "      return;\n"
        "\n"
        "    auto t0 = dxvk::high_resolution_clock::now();\n"
        "\n"
        "    while (!fence.waitFor(value, 50u)) {\n"
        "      if (getDeviceStatus() != VK_SUCCESS)\n"
        "        return;\n"
        "    }\n",
        "dxvk_device.cpp: abort waitForFence promptly on device lost",
    )

    replace_once(
        root / "src/d3d11/d3d11_initializer.cpp",
        "        lock.unlock();\n"
        "        m_memorySignal->wait(targetValue);\n"
        "        lock.lock();\n",
        "        if (m_device->getDeviceStatus() != VK_SUCCESS)\n"
        "          break;\n"
        "        lock.unlock();\n"
        "        while (!m_memorySignal->waitFor(targetValue, 50u)) {\n"
        "          if (m_device->getDeviceStatus() != VK_SUCCESS)\n"
        "            break;\n"
        "        }\n"
        "        lock.lock();\n"
        "        if (m_device->getDeviceStatus() != VK_SUCCESS)\n"
        "          break;\n",
        "d3d11_initializer.cpp: abort AllocStagingBuffer fence wait on device lost",
    )

    replace_once(
        root / "src/dxvk/dxvk_device.h",
        "    VkResult getDeviceStatus() const {\n"
        "      return m_submissionQueue.getLastError();\n"
        "    }\n",
        "    VkResult getDeviceStatus() const {\n"
        "      return m_submissionQueue.getLastError();\n"
        "    }\n"
        "\n"
        "    void markDeviceLost() {\n"
        "      m_submissionQueue.markDeviceLost();\n"
        "    }\n",
        "dxvk_device.h: add markDeviceLost() helper",
    )

    replace_once(
        root / "src/dxvk/dxvk_cs.h",
        "    std::atomic<bool>           m_stopped     = { false };\n"
        "    std::atomic<bool>           m_hasHighPrio = { false };\n",
        "    std::atomic<bool>           m_stopped     = { false };\n"
        "    std::atomic<bool>           m_failed      = { false };\n"
        "    std::atomic<bool>           m_hasHighPrio = { false };\n",
        "dxvk_cs.h: track CS thread abnormal exit state",
    )

    replace_once(
        root / "src/dxvk/dxvk_cs.cpp",
        "  uint64_t DxvkCsThread::dispatchChunk(DxvkCsChunkRef&& chunk) {\n"
        "    uint64_t seq;\n"
        "\n"
        "    { std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      seq = ++m_queueOrdered.seqDispatch;\n",
        "  uint64_t DxvkCsThread::dispatchChunk(DxvkCsChunkRef&& chunk) {\n"
        "    if (unlikely(m_failed.load()))\n"
        "      return m_seqOrdered.load();\n"
        "\n"
        "    uint64_t seq;\n"
        "\n"
        "    { std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      if (unlikely(m_failed.load()))\n"
        "        return m_seqOrdered.load();\n"
        "\n"
        "      seq = ++m_queueOrdered.seqDispatch;\n",
        "dxvk_cs.cpp: drop chunks immediately if CS thread already failed",
    )

    replace_once(
        root / "src/dxvk/dxvk_cs.cpp",
        "  void DxvkCsThread::injectChunk(DxvkCsQueue queue, DxvkCsChunkRef&& chunk, bool synchronize) {\n"
        "    uint64_t timeline = 0u;\n"
        "\n"
        "    { std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      auto& q = getQueue(queue);\n",
        "  void DxvkCsThread::injectChunk(DxvkCsQueue queue, DxvkCsChunkRef&& chunk, bool synchronize) {\n"
        "    if (unlikely(m_failed.load()))\n"
        "      return;\n"
        "\n"
        "    uint64_t timeline = 0u;\n"
        "\n"
        "    { std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "      if (unlikely(m_failed.load()))\n"
        "        return;\n"
        "\n"
        "      auto& q = getQueue(queue);\n",
        "dxvk_cs.cpp: skip injectChunk if CS thread already failed",
    )

    replace_once(
        root / "src/dxvk/dxvk_cs.cpp",
        "      m_condOnSync.wait(lock, [this, queue, timeline] {\n"
        "        return getCounter(queue).load() >= timeline;\n"
        "      });\n",
        "      m_condOnSync.wait(lock, [this, queue, timeline] {\n"
        "        return m_failed.load() || getCounter(queue).load() >= timeline;\n"
        "      });\n",
        "dxvk_cs.cpp: unblock injectChunk waiter if CS thread fails",
    )

    replace_once(
        root / "src/dxvk/dxvk_cs.cpp",
        "  void DxvkCsThread::synchronize(uint64_t seq) {\n"
        "    // Avoid locking if we know the sync is a no-op, may\n"
        "    // reduce overhead if this is being called frequently\n"
        "    if (seq > m_seqOrdered.load()) {\n"
        "      // We don't need to lock the queue here, if synchronization\n"
        "      // happens while another thread is submitting then there is\n"
        "      // an inherent race anyway\n"
        "      if (seq == SynchronizeAll)\n"
        "        seq = m_queueOrdered.seqDispatch;\n"
        "\n"
        "      auto t0 = dxvk::high_resolution_clock::now();\n"
        "\n"
        "      { std::unique_lock<dxvk::mutex> lock(m_counterMutex);\n"
        "        m_condOnSync.wait(lock, [this, seq] {\n"
        "          return m_seqOrdered.load() >= seq;\n"
        "        });\n"
        "      }\n",
        "  void DxvkCsThread::synchronize(uint64_t seq) {\n"
        "    if (unlikely(m_failed.load()))\n"
        "      return;\n"
        "\n"
        "    // Avoid locking if we know the sync is a no-op, may\n"
        "    // reduce overhead if this is being called frequently\n"
        "    if (seq > m_seqOrdered.load()) {\n"
        "      // We don't need to lock the queue here, if synchronization\n"
        "      // happens while another thread is submitting then there is\n"
        "      // an inherent race anyway\n"
        "      if (seq == SynchronizeAll)\n"
        "        seq = m_queueOrdered.seqDispatch;\n"
        "\n"
        "      auto t0 = dxvk::high_resolution_clock::now();\n"
        "\n"
        "      { std::unique_lock<dxvk::mutex> lock(m_counterMutex);\n"
        "        m_condOnSync.wait(lock, [this, seq] {\n"
        "          return m_failed.load() || m_seqOrdered.load() >= seq;\n"
        "        });\n"
        "      }\n",
        "dxvk_cs.cpp: unblock synchronize waiter if CS thread fails",
    )

    replace_once(
        root / "src/dxvk/dxvk_cs.cpp",
        "    } catch (const DxvkError& e) {\n"
        "      Logger::err(\"Exception on CS thread!\");\n"
        "      Logger::err(e.message());\n"
        "    }\n"
        "  }\n",
        "    } catch (const DxvkError& e) {\n"
        "      Logger::err(\"Exception on CS thread!\");\n"
        "      Logger::err(e.message());\n"
        "      m_device->markDeviceLost();\n"
        "    } catch (...) {\n"
        "      Logger::err(\"Unknown exception on CS thread!\");\n"
        "      m_device->markDeviceLost();\n"
        "    }\n"
        "\n"
        "    ordered.clear();\n"
        "    highPrio.clear();\n"
        "\n"
        "    if (!m_stopped.load()) {\n"
        "      { std::unique_lock<dxvk::mutex> lock(m_mutex);\n"
        "        m_failed.store(true);\n"
        "        m_queueOrdered.queue.clear();\n"
        "        m_queueHighPrio.queue.clear();\n"
        "      }\n"
        "      { std::lock_guard lock(m_counterMutex);\n"
        "        m_seqOrdered.store(~0ull);\n"
        "        m_seqHighPrio.store(~0ull);\n"
        "        m_condOnSync.notify_all();\n"
        "      }\n"
        "    }\n"
        "  }\n",
        "dxvk_cs.cpp: mark device lost and wake sync waiters on CS thread exception",
    )

    print("DXVK Adreno 740 UMD patches applied cleanly.")


if __name__ == "__main__":
    main()
