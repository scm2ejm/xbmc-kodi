/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#include "GuiCompositeShaderGLES.h"

#include "ServiceBroker.h"
#include "rendering/RenderSystem.h"
#include "utils/log.h"

extern "C"
{
#include <libavutil/pixfmt.h>
}

#include <algorithm>
#include <array>
#include <cmath>

namespace
{
// ST2084 (PQ) constants
constexpr float ST2084_m1 = 0.1593017578125f; // 2610/16384
constexpr float ST2084_m2 = 78.84375f; // 2523/4096 * 128
constexpr float ST2084_c1 = 0.8359375f; // 3424/4096
constexpr float ST2084_c2 = 18.8515625f; // 2413/4096 * 32
constexpr float ST2084_c3 = 18.6875f; // 2392/4096 * 32

float ForwardPQ(float L)
{
  float Lm1 = std::pow(L, ST2084_m1);
  return std::pow((ST2084_c1 + ST2084_c2 * Lm1) / (1.0f + ST2084_c3 * Lm1), ST2084_m2);
}

// IEC 61966-2-1 sRGB EOTF.
float SRGBToLinear(float v)
{
  return v <= 0.04045f ? v / 12.92f : std::pow((v + 0.055f) / 1.055f, 2.4f);
}

// GL_RGB10_A2 and glTexImage3D are part of GLES 3.0, but "#version 100" shaders
// need the extension to sample a 3D texture.
bool SupportsLUT3D()
{
  const CRenderSystemBase* renderSystem = CServiceBroker::GetRenderSystem();
  unsigned int major{};
  unsigned int minor{};
  renderSystem->GetRenderVersion(major, minor);
  return major >= 3 && renderSystem->IsExtSupported("GL_OES_texture_3D");
}

} // namespace

CGuiCompositeShaderGLES::CGuiCompositeShaderGLES(const std::string& prefix)
  : m_prefix(prefix),
    m_useLUT3D(SupportsLUT3D())
{
  VertexShader()->LoadSource("gles_gui_composite.vert", prefix);
  PixelShader()->LoadSource("gles_gui_composite.frag",
                            m_useLUT3D ? prefix + "#define KODI_GUI_LUT3D 1\n" : prefix);
}

CGuiCompositeShaderGLES::~CGuiCompositeShaderGLES()
{
  if (m_lut3DTexId)
    glDeleteTextures(1, &m_lut3DTexId);
  if (m_lutDegammaTexId)
    glDeleteTextures(1, &m_lutDegammaTexId);
  if (m_lutTFTexId)
    glDeleteTextures(1, &m_lutTFTexId);
}

bool CGuiCompositeShaderGLES::CompileAndLink()
{
  return CGLSLShaderProgram::CompileAndLink() || (m_useLUT3D && FallBackToLUT1D());
}

bool CGuiCompositeShaderGLES::FallBackToLUT1D()
{
  CLog::Log(LOGWARNING, "CGuiCompositeShaderGLES: no 3D LUT, using the 1D LUTs");
  m_useLUT3D = false;
  PixelShader()->LoadSource("gles_gui_composite.frag", m_prefix);
  return CGLSLShaderProgram::CompileAndLink();
}

void CGuiCompositeShaderGLES::OnCompiledAndLinked()
{
  m_hPos = glGetAttribLocation(ProgramHandle(), "a_pos");
  m_hTex = glGetAttribLocation(ProgramHandle(), "a_tex");
  m_hSamp = glGetUniformLocation(ProgramHandle(), "u_samp");
  m_hLut3D = glGetUniformLocation(ProgramHandle(), "u_lut3D");
  m_hLutDegamma = glGetUniformLocation(ProgramHandle(), "u_lutDegamma");
  m_hLutTF = glGetUniformLocation(ProgramHandle(), "u_lutTF");
  m_hProj = glGetUniformLocation(ProgramHandle(), "u_proj");
  m_hOotfGamma = glGetUniformLocation(ProgramHandle(), "u_ootfGamma");
  glUseProgram(ProgramHandle());
  glUniform1i(m_hSamp, 0);
  glUniform1i(m_hLut3D, 1);
  glUniform1i(m_hLutDegamma, 1);
  glUniform1i(m_hLutTF, 2);
  glUseProgram(0);
}

bool CGuiCompositeShaderGLES::OnEnabled()
{
  if (m_proj)
    glUniformMatrix4fv(m_hProj, 1, GL_FALSE, m_proj);

  if (m_useLUT3D)
  {
    if (m_lut3DSdrPeak != m_sdrPeak)
      CreateLUT3D(m_lut3DIsHLG);

    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_3D, m_lut3DTexId);
    glActiveTexture(GL_TEXTURE0);
    return true;
  }

  glUniform1f(m_hOotfGamma, m_ootfGamma);

  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, m_lutDegammaTexId);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, m_lutTFTexId);
  glActiveTexture(GL_TEXTURE0);

  return true;
}

GLuint CGuiCompositeShaderGLES::CreateLUTTexture(const std::vector<float>& data)
{
  while (glGetError() != GL_NO_ERROR)
  {
  }

  GLuint texId;
  glGenTextures(1, &texId);
  glBindTexture(GL_TEXTURE_2D, texId);

  // Prefer GL_R16F (GLES 3.0 core) over GL_LUMINANCE + GL_FLOAT (GLES 2.0).
  // The GLES 3.0 spec tightens format validation for unsized internal formats,
  // and some drivers (e.g. V3D on RPi5) silently reject GL_LUMINANCE + GL_FLOAT
  // despite advertising OES_texture_float. GL_R16F avoids this by using a sized
  // format with well-defined behavior. Half-float precision is sufficient for
  // a 1024-entry LUT.
  bool uploaded = false;
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R16F, data.size(), 1, 0, GL_RED, GL_FLOAT, data.data());
  if (glGetError() == GL_NO_ERROR)
  {
    uploaded = true;
  }
  else
  {
    while (glGetError() != GL_NO_ERROR)
    {
    }
    glTexImage2D(GL_TEXTURE_2D, 0, GL_LUMINANCE, data.size(), 1, 0, GL_LUMINANCE, GL_FLOAT,
                 data.data());
    if (glGetError() == GL_NO_ERROR)
      uploaded = true;
    else
      CLog::Log(LOGERROR,
                "CGuiCompositeShaderGLES::CreateLUTTexture - failed to create {} entry "
                "LUT texture (GL_R16F and GL_LUMINANCE+GL_FLOAT both failed)",
                data.size());
  }

  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_2D, 0);

  if (!uploaded)
  {
    glDeleteTextures(1, &texId);
    return 0;
  }
  return texId;
}

std::vector<float> CGuiCompositeShaderGLES::GenerateDegammaLUT()
{
  std::vector<float> lut(LUT_SIZE);
  for (int i = 0; i < LUT_SIZE; i++)
  {
    float x = static_cast<float>(i) / (LUT_SIZE - 1);
    lut[i] = SRGBToLinear(x);
  }
  return lut;
}

std::vector<float> CGuiCompositeShaderGLES::GeneratePQLUT(float sdrPeak)
{
  // PQ is display-referred (absolute luminance). sdrPeak is in PQ-normalized
  // units (nits / 10000), e.g. 203 nits = 0.0203. The LUT maps the full [0,1]
  // texture coordinate range to ForwardPQ([0, sdrPeak]), giving full LUT
  // resolution across the actual SDR luminance range. The index is the square
  // root of the linear value, as PQ is steepest near black.
  std::vector<float> lut(LUT_SIZE);
  for (int i = 0; i < LUT_SIZE; i++)
  {
    float x = static_cast<float>(i) / (LUT_SIZE - 1);
    lut[i] = ForwardPQ(x * x * sdrPeak);
  }
  return lut;
}

std::vector<uint32_t> CGuiCompositeShaderGLES::GenerateLUT3D(bool hlg, float sdrPeak)
{
  // The conversion is the one that gles_gui_composite.frag does without the 3D LUT.
  // These are the linear values along an axis, from the inverse of its lutCoord.
  std::array<float, LUT3D_SIZE> linear;
  for (int i = 0; i < LUT3D_SIZE; i++)
  {
    const float x = static_cast<float>(i) / (LUT3D_SIZE - 1);
    linear[i] = SRGBToLinear(
        std::max({x * (32.0f / 255.0f), (x - 1.0f / 6.0f) * (96.0f / 255.0f), (x - 0.4f) / 0.6f}));
  }

  // Interpolated from the 1D LUT, as ForwardPQ() for all 3 * 33^3 values is slow.
  const std::vector<float> pqLUT = GeneratePQLUT(sdrPeak);
  auto toPQ = [&pqLUT](float v)
  {
    const float x = std::sqrt(std::min(v, 1.0f)) * (LUT_SIZE - 1);
    const int i = std::min(static_cast<int>(x), LUT_SIZE - 2);
    return pqLUT[i] + (pqLUT[i + 1] - pqLUT[i]) * (x - i);
  };
  auto toHLG = [](float v)
  {
    return v <= 1.0f ? 0.5f * std::sqrt(v) : 0.17883277f * std::log(v - 0.28466892f) + 0.55991073f;
  };
  auto quantize = [](float v)
  { return static_cast<uint32_t>(std::clamp(v, 0.0f, 1.0f) * 1023.0f + 0.5f); };

  std::vector<uint32_t> lut(LUT3D_SIZE * LUT3D_SIZE * LUT3D_SIZE);
  auto entry = lut.begin();
  for (const float b : linear)
  {
    for (const float g : linear)
    {
      for (const float r : linear)
      {
        std::array<float, 3> color{0.6274f * r + 0.3293f * g + 0.0433f * b,
                                   0.0691f * r + 0.9195f * g + 0.0114f * b,
                                   0.0164f * r + 0.0880f * g + 0.8956f * b};
        if (hlg)
        {
          // GUI white (203 nits) relative to the BT.2100 reference display (1000 nits)
          constexpr float white = 203.0f / 1000.0f;
          const float Y = white * (0.2627f * color[0] + 0.6780f * color[1] + 0.0593f * color[2]);
          const float scale = white * 12.0f * std::pow(std::max(1e-6f, Y), (1.0f - 1.2f) / 1.2f);
          for (float& v : color)
            v = toHLG(v * scale);
        }
        else
        {
          for (float& v : color)
            v = toPQ(v);
        }
        *entry++ = quantize(color[0]) | quantize(color[1]) << 10 | quantize(color[2]) << 20;
      }
    }
  }
  return lut;
}

bool CGuiCompositeShaderGLES::CreateLUT3D(bool hlg)
{
  m_lut3DIsHLG = hlg;
  m_lut3DSdrPeak = m_sdrPeak;
  const std::vector<uint32_t> lut = GenerateLUT3D(hlg, m_sdrPeak);

  while (glGetError() != GL_NO_ERROR)
  {
  }

  GLuint texId;
  glGenTextures(1, &texId);
  glBindTexture(GL_TEXTURE_3D, texId);
  glTexImage3D(GL_TEXTURE_3D, 0, GL_RGB10_A2, LUT3D_SIZE, LUT3D_SIZE, LUT3D_SIZE, 0, GL_RGBA,
               GL_UNSIGNED_INT_2_10_10_10_REV, lut.data());
  const bool uploaded = glGetError() == GL_NO_ERROR;
  glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_3D, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
  glBindTexture(GL_TEXTURE_3D, 0);

  if (!uploaded)
  {
    CLog::Log(LOGERROR, "CGuiCompositeShaderGLES::CreateLUT3D - failed to create 3D LUT texture");
    glDeleteTextures(1, &texId);
    return false;
  }

  if (m_lut3DTexId)
    glDeleteTextures(1, &m_lut3DTexId);
  m_lut3DTexId = texId;
  CLog::Log(LOGDEBUG, "CGuiCompositeShaderGLES::CreateLUT3D - created 3D LUT for {}",
            hlg ? "HLG" : "PQ");
  return true;
}

bool CGuiCompositeShaderGLES::CreateLUTs(int colorTransfer)
{
  const bool hlg = colorTransfer == AVCOL_TRC_ARIB_STD_B67;
  if (m_useLUT3D && (hlg || colorTransfer == AVCOL_TRC_SMPTE2084))
  {
    if (CreateLUT3D(hlg))
      return true;
    if (!FallBackToLUT1D())
      return false;
  }

  if (m_lutDegammaTexId)
    glDeleteTextures(1, &m_lutDegammaTexId);
  if (m_lutTFTexId)
    glDeleteTextures(1, &m_lutTFTexId);

  m_lutDegammaTexId = CreateLUTTexture(GenerateDegammaLUT());
  if (!m_lutDegammaTexId)
  {
    CLog::Log(LOGERROR, "CGuiCompositeShaderGLES::CreateLUTs - failed to create degamma LUT");
    return false;
  }

  if (colorTransfer == AVCOL_TRC_SMPTE2084)
  {
    m_lutTFTexId = CreateLUTTexture(GeneratePQLUT(m_sdrPeak));
    if (!m_lutTFTexId)
    {
      CLog::Log(LOGERROR, "CGuiCompositeShaderGLES::CreateLUTs - failed to create PQ LUT");
      return false;
    }
    m_ootfGamma = 0.0f;
    CLog::Log(LOGDEBUG, "CGuiCompositeShaderGLES::CreateLUTs - created PQ LUT ({} entries)",
              LUT_SIZE);
  }
  else if (colorTransfer == AVCOL_TRC_ARIB_STD_B67)
  {
    // HLG: no TF LUT needed, shader computes OETF + inverse OOTF directly.
    // BT.2100: gamma = 1.2 + 0.42 * log10(Lw/1000). For 1000-nit ref: 1.2.
    m_ootfGamma = 1.2f;
    CLog::Log(LOGDEBUG, "CGuiCompositeShaderGLES::CreateLUTs - HLG mode (gamma {})", m_ootfGamma);
  }
  else
  {
    CLog::Log(LOGERROR, "CGuiCompositeShaderGLES::CreateLUTs - unsupported transfer function {}",
              colorTransfer);
    return false;
  }
  return true;
}
