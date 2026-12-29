/*
 *  Copyright (C) 2026 Team Kodi
 *  This file is part of Kodi - https://kodi.tv
 *
 *  SPDX-License-Identifier: GPL-2.0-or-later
 *  See LICENSES/README.md for more information.
 */

#pragma once

#include "guilib/Shader.h"

#include <cstdint>
#include <string>
#include <vector>

class CGuiCompositeShaderGLES : public Shaders::CGLSLShaderProgram
{
public:
  explicit CGuiCompositeShaderGLES(const std::string& prefix);
  ~CGuiCompositeShaderGLES() override;

  void SetProjection(const GLfloat* proj) { m_proj = proj; }

  bool CompileAndLink() override;
  bool CreateLUTs(int colorTransfer);

  GLint GetPosLoc() { return m_hPos; }
  GLint GetTexLoc() { return m_hTex; }

protected:
  void OnCompiledAndLinked() override;
  bool OnEnabled() override;

private:
  // One entry per RGBA8 input value; increase to match GUI bit depth.
  static constexpr int LUT_SIZE = 256;
  // Entries per axis of the 3D LUT, see gles_gui_composite.frag.
  static constexpr int LUT3D_SIZE = 33;

  GLuint CreateLUTTexture(const std::vector<float>& data);
  static std::vector<float> GenerateDegammaLUT();
  static std::vector<float> GeneratePQLUT(float sdrPeak);
  bool FallBackToLUT1D();
  bool CreateLUT3D(bool hlg);
  static std::vector<uint32_t> GenerateLUT3D(bool hlg, float sdrPeak);

  const GLfloat* m_proj{nullptr};
  float m_sdrPeak{203.0f / 10000.0f};

  const std::string m_prefix;
  bool m_useLUT3D;
  bool m_lut3DIsHLG{false};
  float m_lut3DSdrPeak{0.0f}; // of the last 3D LUT
  GLuint m_lut3DTexId{0};
  GLuint m_lutDegammaTexId{0};
  GLuint m_lutTFTexId{0};
  float m_ootfGamma{0.0f};

  GLint m_hPos{-1};
  GLint m_hTex{-1};
  GLint m_hSamp{-1};
  GLint m_hLut3D{-1};
  GLint m_hLutDegamma{-1};
  GLint m_hLutTF{-1};
  GLint m_hProj{-1};
  GLint m_hOotfGamma{-1};
};
