// Draws colours through the real gles_gui_composite.frag, CGuiCompositeShaderGLES and CGuiCompositeGLES with Mesa's software
// renderer, without a display, into a floating point picture, and compares them with the exact sRGB -> PQ/HLG formula.
// That renderer calculates mediump with 16 bits, as mobile GPUs do: 1/8 step of 255 is the finest it can tell for bright colours.
#include "Fakes.h"
#include "ServiceBroker.h"
#include "filesystem/File.h"
#include "filesystem/IFile.h"
#include "rendering/gles/GuiCompositeGLES.h"
#include "rendering/gles/GuiCompositeShaderGLES.h"
#include "rendering/gles/RenderSystemGLES.h"
#include "utils/StringUtils.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <memory>
#include <new>
#include <random>
#include <set>
#include <string>
#include <vector>

#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <gtest/gtest.h>

extern "C"
{
#include <libavutil/pixfmt.h>
}

extern "C" void* _ZTV17CRenderSystemGLES[];

namespace
{
constexpr int PQ = AVCOL_TRC_SMPTE2084;
constexpr int HLG = AVCOL_TRC_ARIB_STD_B67;
constexpr double WHITE = 203.0 / 10000.0;
constexpr int SIZE = 256; // of the picture
constexpr const char* EXTENSION = " GL_OES_texture_3D ";
using Color = std::array<double, 3>;
using Pixel = std::array<float, 4>;
using Pixel8 = std::array<uint8_t, 4>;

// The constructor starts half of Kodi. The tests only need the virtual functions and the members set here
alignas(CRenderSystemGLES) char g_renderSystem[sizeof(CRenderSystemGLES)]{};
CRenderSystemGLES& RenderSystem() { return reinterpret_cast<CRenderSystemGLES&>(g_renderSystem); }

bool g_failTexImage3D, g_failShader3D;
int g_texImage3D;
std::multiset<GLuint> g_textures;

double ToPQ(double l)
{
  const double p = std::pow(l, 2610.0 / 16384);
  return std::pow((3424.0 / 4096 + 2413.0 / 128 * p) / (1 + 2392.0 / 128 * p), 2523.0 / 32);
}
double ToLinear(double v) { return v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4); }
Color Exact(const Color& c, int transfer, double white)
{
  const double r = ToLinear(c[0]), g = ToLinear(c[1]), b = ToLinear(c[2]);
  Color l{0.6274 * r + 0.3293 * g + 0.0433 * b, 0.0691 * r + 0.9195 * g + 0.0114 * b, 0.0164 * r + 0.0880 * g + 0.8956 * b};
  if (transfer == PQ)
  {
    for (double& v : l)
      v = ToPQ(std::min(v, 1.0) * white);
    return l;
  }
  const double w = white * 10; // of 1000 nits
  const double scale = 12 * w * std::pow(std::max(1e-6, w * (0.2627 * l[0] + 0.6780 * l[1] + 0.0593 * l[2])), 1 / 1.2 - 1);
  for (double& v : l)
  {
    v *= scale;
    v = std::min(1.0, v <= 1 ? 0.5 * std::sqrt(v) : 0.17883277 * std::log(v - 0.28466892) + 0.55991073);
  }
  return l;
}
} // namespace

CRenderSystemBase* CServiceBroker::GetRenderSystem() { return &RenderSystem(); }
std::vector<std::string> KODI::UTILS::StringUtils::Split(std::string_view input, std::string_view, unsigned int) { return {std::string(input)}; }

// special://xbmc/system/shaders/ is the folder in the source tree
XFILE::CFileStreamBuffer::CFileStreamBuffer(int) : m_file(nullptr), m_buffer(nullptr), m_backsize(0) {}
XFILE::CFileStreamBuffer::~CFileStreamBuffer() { delete[] m_buffer; }
XFILE::CFileStreamBuffer::int_type XFILE::CFileStreamBuffer::underflow() { return traits_type::eof(); }
std::streamsize XFILE::CFileStreamBuffer::showmanyc() { return 0; }
XFILE::CFileStreamBuffer::pos_type XFILE::CFileStreamBuffer::seekoff(off_type, std::ios_base::seekdir, std::ios_base::openmode) { return -1; }
XFILE::CFileStreamBuffer::pos_type XFILE::CFileStreamBuffer::seekpos(pos_type, std::ios_base::openmode) { return -1; }
XFILE::CFileStream::CFileStream(int) : std::istream(&m_buffer), m_buffer(0) {}
XFILE::CFileStream::~CFileStream() = default;
bool XFILE::CFileStream::Open(const std::string& name)
{
  const std::string prefix = "special://xbmc/system/shaders/";
  std::ifstream file(std::getenv("KODI_SHADERS") + name.substr(prefix.size()));
  const std::string text{std::istreambuf_iterator<char>(file), {}};
  m_buffer.m_buffer = new char[text.size()];
  std::copy(text.begin(), text.end(), m_buffer.m_buffer);
  m_buffer.setg(m_buffer.m_buffer, m_buffer.m_buffer, m_buffer.m_buffer + text.size());
  return !text.empty();
}

extern "C"
{
void __real_glTexImage3D(GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
void __real_glGenTextures(GLsizei, GLuint*);
void __real_glDeleteTextures(GLsizei, const GLuint*);
void __real_glShaderSource(GLuint, GLsizei, const GLchar* const*, const GLint*);

void __wrap_glTexImage3D(GLenum a, GLint b, GLint c, GLsizei d, GLsizei e, GLsizei f, GLint g, GLenum h, GLenum i, const void* j)
{
  g_texImage3D++;
  __real_glTexImage3D(a, b, c, g_failTexImage3D ? -1 : d, e, f, g, h, i, j);
}
void __wrap_glGenTextures(GLsizei n, GLuint* t)
{
  __real_glGenTextures(n, t);
  g_textures.insert(t, t + n);
}
void __wrap_glDeleteTextures(GLsizei n, const GLuint* t)
{
  __real_glDeleteTextures(n, t);
  for (int i = 0; i < n; i++)
    g_textures.erase(t[i]);
}
void __wrap_glShaderSource(GLuint s, GLsizei n, const GLchar* const* text, const GLint* length)
{
  const GLchar* broken = "#version 100\nnot a shader";
  __real_glShaderSource(s, n, g_failShader3D && strstr(*text, "sampler3D") && strstr(*text, "#define KODI_GUI_LUT3D") ? &broken : text, length);
}
}

//! GLES2 needs a context of its own, which Mesa only makes with MESA_GLES_VERSION_OVERRIDE=2.0: build.sh runs the program a second time
enum class Device
{
  GLES3,
  GLES2,
  GLES3_WITHOUT_EXTENSION
};

class TestGuiLut : public ::testing::TestWithParam<Device>
{
protected:
  static void SetUpTestSuite()
  {
    setenv("LIBGL_ALWAYS_SOFTWARE", "1", 1);
    m_display = eglGetPlatformDisplay(EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr);
    ASSERT_TRUE(eglInitialize(m_display, nullptr, nullptr));
    ASSERT_TRUE(eglBindAPI(EGL_OPENGL_ES_API));
    const EGLint a[]{EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_NONE};
    EGLConfig config;
    EGLint count = 0;
    ASSERT_TRUE(eglChooseConfig(m_display, a, &config, 1, &count) && count == 1);
    const EGLint c[]{EGL_CONTEXT_CLIENT_VERSION, std::getenv("MESA_GLES_VERSION_OVERRIDE") ? 2 : 3, EGL_NONE};
    m_context = eglCreateContext(m_display, config, EGL_NO_CONTEXT, c);
    const EGLint s[]{EGL_WIDTH, SIZE, EGL_HEIGHT, SIZE, EGL_NONE};
    m_surface = eglCreatePbufferSurface(m_display, config, s);
    ASSERT_TRUE(eglMakeCurrent(m_display, m_surface, m_surface, m_context));
  }
  static void TearDownTestSuite()
  {
    eglMakeCurrent(m_display, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroySurface(m_display, m_surface);
    eglDestroyContext(m_display, m_context);
    eglTerminate(m_display);
  }
  void SetUp() override
  {
    *reinterpret_cast<void***>(g_renderSystem) = _ZTV17CRenderSystemGLES + 2;
    new (&RenderSystem().m_RenderExtensions) std::string(" ");
    RenderSystem().m_RenderExtensions += reinterpret_cast<const char*>(glGetString(GL_EXTENSIONS));
    RenderSystem().m_RenderExtensions += " ";
    ASSERT_NE(std::string::npos, RenderSystem().m_RenderExtensions.find(EXTENSION));
    if (GetParam() == Device::GLES3_WITHOUT_EXTENSION)
      RenderSystem().m_RenderExtensions.erase(RenderSystem().m_RenderExtensions.find(EXTENSION), strlen(EXTENSION) - 1);
    ASSERT_EQ(2, std::sscanf(reinterpret_cast<const char*>(glGetString(GL_VERSION)), "OpenGL ES %u.%u", &RenderSystem().m_RenderVersionMajor, &RenderSystem().m_RenderVersionMinor));
    ASSERT_EQ(GLES2() ? 2u : 3u, RenderSystem().m_RenderVersionMajor);
    RenderSystem().m_RenderVersionMinor = 0; // or it looks for the shader in GLES/3.1, which does not have it
    new (&RenderSystem().m_guiUnitQuad) KODI::UTILS::GL::CGLBufferObject{GL_ARRAY_BUFFER};
    g_failTexImage3D = g_failShader3D = false;
    g_texImage3D = 0;
    g_textures.clear();

    glGenFramebuffers(1, &m_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    m_target = GLES2() ? Texture(GL_RGBA8, GL_UNSIGNED_BYTE, SIZE, SIZE, nullptr) : Texture(GL_RGBA32F, GL_FLOAT, SIZE, SIZE, nullptr);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_target, 0);
    ASSERT_EQ(static_cast<GLenum>(GL_FRAMEBUFFER_COMPLETE), glCheckFramebufferStatus(GL_FRAMEBUFFER));
    glViewport(0, 0, SIZE, SIZE);
    glDisable(GL_BLEND);
    FAKES::TakeLog();
  }
  void TearDown() override
  {
    m_shader.reset();
    glBindFramebuffer(GL_FRAMEBUFFER, 0);
    glDeleteFramebuffers(1, &m_fbo);
    glDeleteTextures(1, &m_target);
    EXPECT_TRUE(g_textures.empty()) << "textures left behind: " << g_textures.size();
    EXPECT_EQ(static_cast<GLenum>(GL_NO_ERROR), glGetError());
    RenderSystem().m_guiUnitQuad.~CGLBufferObject();
    RenderSystem().m_RenderExtensions.~basic_string();
  }

  static GLuint Texture(GLenum format, GLenum type, int w, int h, const void* data)
  {
    GLuint t;
    glGenTextures(1, &t);
    glBindTexture(GL_TEXTURE_2D, t);
    glTexImage2D(GL_TEXTURE_2D, 0, GLES2() ? GL_RGBA : format, w, h, 0, GL_RGBA, type, data);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    return t;
  }
  static bool GLES2() { return GetParam() == Device::GLES2; }
  static bool Lut3D() { return GetParam() == Device::GLES3; }
  //! GLES 2 can only draw 8 bits per channel here
  static constexpr double STEP = 1.0 / 255;
  static double Rounding() { return GLES2() ? 0.5 * STEP : 0; }

  void Create(int transfer, double white = WHITE, const std::string& prefix = "")
  {
    m_shader = std::make_unique<CGuiCompositeShaderGLES>(prefix);
    m_shader->m_sdrPeak = static_cast<float>(white);
    ASSERT_TRUE(m_shader->CompileAndLink());
    ASSERT_TRUE(m_shader->CreateLUTs(transfer));
  }
  //! Draws the picture pixel for pixel over a background of 0.25
  std::vector<Pixel> Draw(GLuint gui)
  {
    glClearColor(0.25f, 0.25f, 0.25f, 0.25f);
    glClear(GL_COLOR_BUFFER_BIT);
    const GLfloat projection[]{2, 0, 0, 0, 0, 2, 0, 0, 0, 0, -1, 0, -1, -1, 0, 1};
    const GLfloat quad[]{0, 0, 1, 0, 0, 1, 1, 1};
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, gui);
    m_shader->SetProjection(projection);
    EXPECT_TRUE(m_shader->Enable());
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    for (GLint loc : {m_shader->GetPosLoc(), m_shader->GetTexLoc()})
    {
      glVertexAttribPointer(loc, 2, GL_FLOAT, GL_FALSE, 0, quad);
      glEnableVertexAttribArray(loc);
    }
    glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
    m_shader->Disable();
    std::vector<Pixel> result(SIZE * SIZE);
    if (GLES2())
    {
      std::vector<Pixel8> bytes(SIZE * SIZE);
      glReadPixels(0, 0, SIZE, SIZE, GL_RGBA, GL_UNSIGNED_BYTE, bytes.data());
      for (size_t i = 0; i < bytes.size(); i++)
        std::transform(bytes[i].begin(), bytes[i].end(), result[i].begin(), [](uint8_t v) { return v / 255.0f; });
    }
    else
      glReadPixels(0, 0, SIZE, SIZE, GL_RGBA, GL_FLOAT, result.data());
    EXPECT_EQ(static_cast<GLenum>(GL_NO_ERROR), glGetError());
    return result;
  }
  std::vector<Pixel> Draw(const std::vector<Pixel8>& gui)
  {
    const GLuint t = Texture(GL_RGBA8, GL_UNSIGNED_BYTE, SIZE, SIZE, gui.data());
    auto result = Draw(t);
    glDeleteTextures(1, &t);
    return result;
  }
  //! All grey levels, all colours below 16/255, many below 64/255 and many of all
  static const std::vector<Pixel8>& Colors()
  {
    static const std::vector<Pixel8> colors = []
    {
      std::vector<Pixel8> c;
      std::mt19937 random(1);
      for (int i = 0; i < 256; i++)
        c.push_back({uint8_t(i), uint8_t(i), uint8_t(i), 255});
      for (int i = 0; i < 4096; i++)
        c.push_back({uint8_t(i & 15), uint8_t(i >> 4 & 15), uint8_t(i >> 8), 255});
      while (c.size() < SIZE * SIZE)
      {
        const uint8_t mask = c.size() & 1 ? 63 : 255;
        c.push_back({uint8_t(random() & mask), uint8_t(random() & mask), uint8_t(random() & mask), 255});
      }
      return c;
    }();
    return colors;
  }
  //! In steps of 255
  struct Error
  {
    double max{}, sum{};
    int count{};
    void Add(const Pixel& p, const Color& e)
    {
      for (int i = 0; i < 3; i++)
      {
        const double d = std::abs(p[i] - e[i]) * 255;
        max = std::max(max, d);
        sum += d;
        count++;
      }
    }
  };
  void ExpectExact(int transfer, double white, double limit)
  {
    const auto pixels = Draw(Colors());
    Error all, dark, grey;
    for (size_t i = 0; i < pixels.size(); i++)
    {
      const Pixel8& c = Colors()[i];
      const Color exact = Exact({c[0] / 255.0, c[1] / 255.0, c[2] / 255.0}, transfer, white);
      all.Add(pixels[i], exact);
      if (std::max({c[0], c[1], c[2]}) < 8)
        dark.Add(pixels[i], exact);
      if (i < 256)
        grey.Add(pixels[i], exact);
    }
    printf("  %s %4.0f nits: error of the greys max %.2f mean %.3f, below 8/255 max %.2f mean %.3f, all max %.2f mean %.3f\n",
           transfer == PQ ? "PQ " : "HLG", white * 10000, grey.max, grey.sum / grey.count, dark.max, dark.sum / dark.count, all.max,
           all.sum / all.count);
    EXPECT_LT(all.max, limit + Rounding() * 255);
  }

  static inline EGLDisplay m_display{};
  static inline EGLContext m_context{};
  static inline EGLSurface m_surface{};
  GLuint m_fbo{}, m_target{};
  std::unique_ptr<CGuiCompositeShaderGLES> m_shader;
};

TEST_P(TestGuiLut, PQIsExact)
{
  // white levels other than 203 nits only exist in CoreELEC's branch
  for (double white : {83.0 / 10000, WHITE, 1000.0 / 10000})
  {
    Create(PQ, white);
    ExpectExact(PQ, white, Lut3D() ? 0.75 : 0.3);
  }
}

TEST_P(TestGuiLut, HLGIsExact)
{
  Create(HLG);
  ExpectExact(HLG, WHITE, Lut3D() ? 0.75 : 0.3);
}

TEST_P(TestGuiLut, LimitedRange)
{
  for (int transfer : {PQ, HLG})
  {
    Create(transfer);
    const auto full = Draw(Colors());
    Create(transfer, WHITE, "#define KODI_LIMITED_RANGE 1\n");
    const auto limited = Draw(Colors());
    for (size_t i = 0; i < full.size(); i++)
      for (int c = 0; c < 3; c++)
        ASSERT_NEAR(full[i][c] * 219 / 255 + 16.0 / 255, limited[i][c], 1e-3 + 2 * Rounding()) << i;
  }
}

TEST_P(TestGuiLut, GreysRiseWithoutAStepBack)
{
  for (int transfer : {PQ, HLG})
  {
    Create(transfer);
    const auto pixels = Draw(Colors());
    for (int c = 0; c < 3; c++)
    {
      EXPECT_NEAR(0, pixels[0][c], 1e-5);
      EXPECT_NEAR(transfer == PQ ? 0.5807 : 0.7500, pixels[255][c], 1e-3 + Rounding());
      for (int i = 1; i < 256; i++)
        EXPECT_LE(pixels[i - 1][c], pixels[i][c]) << i;
    }
  }
}

TEST_P(TestGuiLut, AlphaIsSquaredAndEmptyPixelsAreNotTouched)
{
  Create(PQ);
  auto colors = Colors();
  const auto opaque = Draw(colors);
  for (size_t i = 0; i < colors.size(); i++)
    colors[i][3] = i % 256;
  const auto pixels = Draw(colors);
  for (size_t i = 0; i < pixels.size(); i++)
  {
    const float a = i % 256 / 255.0f;
    if (a == 0)
      for (float v : pixels[i])
        ASSERT_NEAR(0.25f, v, Rounding()) << i;
    else
      ASSERT_TRUE(std::equal(opaque[i].begin(), opaque[i].begin() + 3, pixels[i].begin()) && std::abs(pixels[i][3] - a * a) < 2e-3 + Rounding()) << i;
  }
}

TEST_P(TestGuiLut, ValuesOutsideTheRangeAreCutOff)
{
  std::vector<Pixel> in(SIZE * SIZE), cut(SIZE * SIZE);
  std::mt19937 random(2);
  for (size_t i = 0; i < in.size(); i++)
    for (int c = 0; c < 4; c++)
    {
      in[i][c] = c == 3 ? 1.0f : random() % 3000 / 1000.0f - 1.0f;
      cut[i][c] = std::clamp(in[i][c], 0.0f, 1.0f);
    }
  for (int transfer : {PQ, HLG})
  {
    Create(transfer);
    const GLuint a = Texture(GL_RGBA32F, GL_FLOAT, SIZE, SIZE, in.data()), b = Texture(GL_RGBA32F, GL_FLOAT, SIZE, SIZE, cut.data());
    const auto x = Draw(a), y = Draw(b);
    for (size_t i = 0; i < x.size(); i++)
      for (int c = 0; c < 3; c++)
        ASSERT_NEAR(y[i][c], x[i][c], 1e-3 + 2 * Rounding()) << i;
    glDeleteTextures(1, &a);
    glDeleteTextures(1, &b);
  }
}

TEST_P(TestGuiLut, OneLookUpForTheConversionWhereTheDeviceCanDoIt)
{
  Create(PQ);
  GLint count = 0;
  glGetProgramiv(m_shader->ProgramHandle(), GL_ACTIVE_UNIFORMS, &count);
  std::multiset<GLenum> samplers;
  for (int i = 0; i < count; i++)
  {
    GLchar name[64];
    GLint size;
    GLenum type;
    glGetActiveUniform(m_shader->ProgramHandle(), i, sizeof name, nullptr, &size, &type, name);
    if (type == GL_SAMPLER_2D || type == GL_SAMPLER_3D)
      samplers.insert(type);
  }
  if (Lut3D())
    EXPECT_EQ((std::multiset<GLenum>{GL_SAMPLER_2D, GL_SAMPLER_3D}), samplers);
  else
    EXPECT_EQ((std::multiset<GLenum>{GL_SAMPLER_2D, GL_SAMPLER_2D, GL_SAMPLER_2D}), samplers);
  EXPECT_EQ(Lut3D() ? 1 : 0, g_texImage3D);
}

// SetSdrPeak() of xbmc#30630 only sets m_sdrPeak where the 1D LUT isn't in use
TEST_P(TestGuiLut, NewWhiteLevelIsUsed)
{
  if (!Lut3D())
    GTEST_SKIP() << "SetSdrPeak() rebuilds the 1D LUT itself";
  Create(PQ);
  Draw(Colors());
  EXPECT_EQ(1, g_texImage3D);
  m_shader->m_sdrPeak = 0.0400f;
  ExpectExact(PQ, 0.0400, 0.75);
  EXPECT_EQ(2, g_texImage3D);
  const auto before = Draw(Colors());
  g_failTexImage3D = true;
  m_shader->m_sdrPeak = 0.0100f;
  EXPECT_EQ(before, Draw(Colors())); // keeps the last one, and does not try again for every frame
  EXPECT_EQ(before, Draw(Colors()));
  EXPECT_EQ(3, g_texImage3D);
  g_failTexImage3D = false;
  EXPECT_TRUE(m_shader->CreateLUTs(HLG));
  m_shader->m_sdrPeak = 0.0200f;
  ExpectExact(HLG, WHITE, 0.75); // HLG white is fixed, as with the 1D LUTs
}

TEST_P(TestGuiLut, FallsBackToTheOtherPath)
{
  for (bool shader : {true, false})
    for (int transfer : {PQ, HLG})
    {
      g_failShader3D = shader;
      g_failTexImage3D = !shader;
      Create(transfer);
      EXPECT_EQ(Lut3D(), FAKES::TakeLog().find("no 3D LUT") != std::string::npos);
      const int tried = g_texImage3D;
      ExpectExact(transfer, WHITE, 0.3);
      const int other = transfer == PQ ? HLG : PQ;
      EXPECT_TRUE(m_shader->CreateLUTs(other));
      ExpectExact(other, WHITE, 0.3);
      EXPECT_EQ(tried, g_texImage3D);
      // the same through the class that switches the compositing on and off
      for (bool limited : {false, true})
      {
        CGuiCompositeGLES composite;
        EXPECT_TRUE(composite.Enable(transfer, limited));
        EXPECT_TRUE(composite.IsActive());
      }
    }
  // with a working table, when the film changes to the other transfer function
  g_failShader3D = g_failTexImage3D = false;
  Create(PQ);
  Draw(Colors());
  g_failTexImage3D = true;
  EXPECT_TRUE(m_shader->CreateLUTs(HLG));
  ExpectExact(HLG, WHITE, 0.3);
}

TEST_P(TestGuiLut, UnsupportedTransferFunction)
{
  Create(PQ);
  EXPECT_FALSE(m_shader->CreateLUTs(AVCOL_TRC_BT709));
  EXPECT_NE(std::string::npos, FAKES::TakeLog().find("unsupported transfer function 1"));
}

TEST_P(TestGuiLut, StateForOtherCode)
{
  Create(PQ);
  const GLuint other = Texture(GL_RGBA8, GL_UNSIGNED_BYTE, SIZE, SIZE, Colors().data());
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, other);
  glActiveTexture(GL_TEXTURE0);
  Draw(Colors());
  GLint value;
  glGetIntegerv(GL_ACTIVE_TEXTURE, &value);
  EXPECT_EQ(GL_TEXTURE0, value);
  if (Lut3D())
  {
    glActiveTexture(GL_TEXTURE1);
    glGetIntegerv(GL_TEXTURE_BINDING_2D, &value);
    EXPECT_EQ(static_cast<GLint>(other), value);
    glActiveTexture(GL_TEXTURE0);
  }
  EXPECT_EQ("", FAKES::TakeLog().find("rror") == std::string::npos ? "" : "an error in the log");
  glDeleteTextures(1, &other);
}

// the way from the window system's calls to the screen, with the size of a 4K screen in one direction
TEST_P(TestGuiLut, WholeComposite)
{
  glBindFramebuffer(GL_FRAMEBUFFER, 0);
  constexpr int WIDTH = 3840, HEIGHT = 4;
  GLuint screen = Texture(GL_RGBA8, GL_UNSIGNED_BYTE, WIDTH, HEIGHT, nullptr);
  for (bool limited : {false, true})
  {
    CGuiCompositeGLES composite;
    ASSERT_TRUE(composite.Enable(PQ, limited));
    ASSERT_TRUE(composite.Prepare(WIDTH, HEIGHT, false));
    // the GUI: every column another colour than its neighbours
    std::vector<Pixel8> gui(WIDTH * HEIGHT);
    for (size_t i = 0; i < gui.size(); i++)
      gui[i] = Colors()[5000 + i % WIDTH];
    glBindTexture(GL_TEXTURE_2D, composite.m_guiFbo.Texture());
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, gui.data());
    composite.m_guiWillRender = true;
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, screen, 0);
    glViewport(0, 0, WIDTH, HEIGHT);
    composite.Composite(RenderSystem(), false, 1);
    std::vector<Pixel8> pixels(WIDTH * HEIGHT);
    glReadPixels(0, 0, WIDTH, HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, pixels.data());
    int wrong = 0;
    for (size_t i = 0; i < pixels.size(); i++)
    {
      const Color e = Exact({gui[i][0] / 255.0, gui[i][1] / 255.0, gui[i][2] / 255.0}, PQ, WHITE);
      for (int c = 0; c < 3; c++)
        wrong += std::abs((limited ? e[c] * 219 + 16 : e[c] * 255) - pixels[i][c]) > 1.0;
    }
    EXPECT_EQ(0, wrong) << "limited " << limited;
    composite.Disable();
  }
  glDeleteTextures(1, &screen);
}

TEST_P(TestGuiLut, TimeToBuildTheTables)
{
  for (int transfer : {PQ, HLG})
  {
    Create(transfer);
    double best = 1e9;
    for (int i = 0; i < 20; i++)
    {
      const auto start = std::chrono::steady_clock::now();
      ASSERT_TRUE(m_shader->CreateLUTs(transfer));
      best = std::min(best, std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count());
    }
    printf("  %s: %.2f ms on this PC\n", transfer == PQ ? "PQ " : "HLG", best);
  }
}

INSTANTIATE_TEST_SUITE_P(Devices,
                         TestGuiLut,
                         ::testing::Values(Device::GLES3, Device::GLES2, Device::GLES3_WITHOUT_EXTENSION),
                         [](const auto& info) {
                           return info.param == Device::GLES3 ? "GLES3" : info.param == Device::GLES2 ? "GLES2" : "GLES3WithoutExtension";
                         });
