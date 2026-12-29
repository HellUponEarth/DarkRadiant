// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "CameraPicture.h"

#include "icameraview.h"
#include "igl.h"
#include "irender.h"
#include "render/CamRenderer.h"
#include "render/RenderableCollectionWalker.h"
#include "render/View.h"
#include "wxutil/GLWidget.h"
#include "wxutil/GLContext.h"

#include <memory>
#include <stdexcept>
#include <wx/app.h>
#include <wx/glcanvas.h>
#include <wx/image.h>
#include <wx/mstream.h>

namespace claude
{

namespace
{

wxGLCanvas* findCanvas(const wxWindowList& windows)
{
    for (auto window : windows)
    {
        auto canvas = dynamic_cast<wxGLCanvas*>(window);
        if (canvas && canvas->IsShownOnScreen()) return canvas;

        if (auto found = findCanvas(window->GetChildren())) return found;
    }

    return nullptr;
}

// All views of DarkRadiant share one context. It can only be made current together with a visible window.
void activateContext()
{
    auto context = std::dynamic_pointer_cast<wxutil::GLContext>(GlobalOpenGLContext().getSharedContext());
    auto canvas = findCanvas(wxTopLevelWindows);

    if (!context || !canvas || !canvas->SetCurrent(context->get()))
    {
        throw std::runtime_error("DarkRadiant shows no 3D or 2D view right now, so it cannot draw. "
            "Its window must be open and not minimised.");
    }
}

// Colour and depth buffer in graphics memory. The windows of the user stay untouched.
class OffscreenBuffer
{
public:
    OffscreenBuffer(int width, int height)
    {
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &_previousBuffer);
        glGetIntegerv(GL_VIEWPORT, _previousViewport);

        glGenRenderbuffers(2, _buffers);
        glBindRenderbuffer(GL_RENDERBUFFER, _buffers[0]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_RGBA8, width, height);
        glBindRenderbuffer(GL_RENDERBUFFER, _buffers[1]);
        glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, width, height);
        glBindRenderbuffer(GL_RENDERBUFFER, 0);

        glGenFramebuffers(1, &_frame);
        glBindFramebuffer(GL_FRAMEBUFFER, _frame);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, _buffers[0]);
        glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, _buffers[1]);
        _complete = glCheckFramebufferStatus(GL_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE;
    }

    ~OffscreenBuffer()
    {
        glBindFramebuffer(GL_FRAMEBUFFER, static_cast<GLuint>(_previousBuffer));
        glDeleteFramebuffers(1, &_frame);
        glDeleteRenderbuffers(2, _buffers);
        glViewport(_previousViewport[0], _previousViewport[1], _previousViewport[2], _previousViewport[3]);
    }

    OffscreenBuffer(const OffscreenBuffer&) = delete;
    OffscreenBuffer& operator=(const OffscreenBuffer&) = delete;

    bool complete() const { return _complete; }

    // Something may have switched back to the window while drawing
    bool bound() const
    {
        GLint current = 0;
        glGetIntegerv(GL_FRAMEBUFFER_BINDING, &current);
        return static_cast<GLuint>(current) == _frame;
    }

private:
    GLuint _frame = 0;
    GLuint _buffers[2] = {};
    GLint _previousBuffer = 0;
    GLint _previousViewport[4] = {};
    bool _complete = false;
};

// Materials are set up either for lighting or for the plain textured view, whichever the user's camera shows.
// Changing over takes a moment on a big level, so it only happens when the picture needs the other one.
class ScopedShaderProgram
{
public:
    explicit ScopedShaderProgram(RenderSystem::ShaderProgram program) :
        _previous(GlobalRenderSystem().getCurrentShaderProgram())
    {
        GlobalRenderSystem().setShaderProgram(program);
    }

    ~ScopedShaderProgram()
    {
        GlobalRenderSystem().setShaderProgram(_previous);
    }

    ScopedShaderProgram(const ScopedShaderProgram&) = delete;
    ScopedShaderProgram& operator=(const ScopedShaderProgram&) = delete;

private:
    RenderSystem::ShaderProgram _previous;
};

}

std::string CameraPicture::take(const Vector3& origin, const Vector3& angles, int width, int height, Mode mode)
{
    activateContext();

    if (!GLEW_VERSION_3_0 && !GLEW_ARB_framebuffer_object)
    {
        throw std::runtime_error("This graphics driver cannot draw into memory.");
    }

    if (mode == Mode::Lit && !GlobalRenderSystem().shaderProgramsAvailable())
    {
        throw std::runtime_error("This graphics driver cannot show lighting. Ask for the textured mode.");
    }

    ScopedShaderProgram program(mode == Mode::Lit ? RenderSystem::SHADER_PROGRAM_INTERACTION : RenderSystem::SHADER_PROGRAM_NONE);
    OffscreenBuffer buffer(width, height);
    if (!buffer.complete()) throw std::runtime_error("The graphics driver refused a picture of this size.");

    _width = width;
    _height = height;
    _origin = origin;
    _depth.clear();

    draw(origin, angles, mode);

    if (!buffer.bound()) throw std::runtime_error("The picture went to the window instead of into memory.");

    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    _depth.resize(static_cast<std::size_t>(width) * height);
    glReadPixels(0, 0, width, height, GL_DEPTH_COMPONENT, GL_FLOAT, _depth.data());

    wxImage image(width, height, false);
    glReadPixels(0, 0, width, height, GL_RGB, GL_UNSIGNED_BYTE, image.GetData());
    glPixelStorei(GL_PACK_ALIGNMENT, 4);

    if (!wxImage::FindHandler(wxBITMAP_TYPE_PNG)) wxImage::AddHandler(new wxPNGHandler);

    wxMemoryOutputStream stream;

    if (!image.Mirror(false).SaveFile(stream, wxBITMAP_TYPE_PNG))
    {
        throw std::runtime_error("The picture could not be stored as PNG.");
    }

    std::string png(stream.GetSize(), 0);
    stream.CopyTo(&png[0], png.size());
    return png;
}

// The same steps as CamWnd::Cam_Draw, without grid, text and selection colours. Keep the two in line.
void CameraPicture::draw(const Vector3& origin, const Vector3& angles, Mode mode)
{
    render::View view(true);
    auto camera = GlobalCameraManager().createCamera(view, [](bool) {});

    // New cameras start where another one was moved last
    auto release = std::shared_ptr<void>(nullptr, [&](void*) { GlobalCameraManager().destroyCamera(camera); });

    camera->setDeviceDimensions(_width, _height);
    camera->setOriginAndAngles(origin, angles);
    _viewProjection = view.GetViewProjection();

    glViewport(0, 0, _width, _height);
    glDepthMask(GL_TRUE);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0, 0, 0, 0);
    glClearDepth(1);
    glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);

    glMatrixMode(GL_PROJECTION);
    glLoadMatrixd(camera->getProjection());
    glMatrixMode(GL_MODELVIEW);
    glLoadMatrixd(camera->getModelView());

    unsigned int flags = RENDER_DEPTHTEST | RENDER_MASKCOLOUR | RENDER_DEPTHWRITE | RENDER_ALPHATEST | RENDER_BLEND
        | RENDER_CULLFACE | RENDER_OFFSETLINE | RENDER_VERTEX_COLOUR | RENDER_FILL | RENDER_LIGHTING
        | RENDER_TEXTURE_2D | RENDER_SMOOTH | RENDER_SCALED;

    if (mode == Mode::Lit)
    {
        flags |= RENDER_TEXTURE_CUBEMAP | RENDER_BUMP | RENDER_PROGRAM;
    }
    else
    {
        // One soft light from the viewer, so that walls do not blend into each other
        const auto& forward = camera->getForwardVector();
        const GLfloat direction[4] = { static_cast<GLfloat>(forward.x()), static_cast<GLfloat>(forward.y()), static_cast<GLfloat>(forward.z()), 0 };
        const GLfloat strength[4] = { 0.4f, 0.4f, 0.4f, 1 };
        glLightfv(GL_LIGHT0, GL_POSITION, direction);
        glLightfv(GL_LIGHT0, GL_AMBIENT, strength);
        glLightfv(GL_LIGHT0, GL_DIFFUSE, strength);
        glEnable(GL_LIGHT0);
    }

    render::CamRenderer::HighlightShaders noHighlights;
    render::CamRenderer renderer(view, noHighlights);

    GlobalRenderSystem().startFrame();
    renderer.prepare();
    render::RenderableCollectionWalker::CollectRenderablesInScene(renderer, view);

    if (mode == Mode::Lit)
    {
        GlobalRenderSystem().renderLitScene(flags, view);
    }
    else
    {
        GlobalRenderSystem().renderFullBrightScene(RenderViewType::Camera, flags, view);
    }

    renderer.cleanup();
    GlobalRenderSystem().endFrame();
    glBindTexture(GL_TEXTURE_2D, 0);
}

bool CameraPicture::locate(int x, int y, Vector3& position) const
{
    if (_depth.empty() || x < 0 || y < 0 || x >= _width || y >= _height) return false;

    auto row = _height - 1 - y;
    auto depth = _depth[static_cast<std::size_t>(row) * _width + x];
    if (depth >= 1) return false;

    auto point = _viewProjection.getFullInverse().transform(
        Vector4((x + 0.5) / _width * 2 - 1, (row + 0.5) / _height * 2 - 1, depth * 2.0 - 1, 1));

    position = Vector3(point.x(), point.y(), point.z()) / point.w();
    return true;
}

bool CameraPicture::project(const Vector3& position, int& x, int& y, bool& hidden) const
{
    auto point = _viewProjection.transform(Vector4(position.x(), position.y(), position.z(), 1));

    if (_depth.empty() || point.w() <= 0) return false;

    x = static_cast<int>(std::floor((point.x() / point.w() + 1) / 2 * _width));
    y = static_cast<int>(std::floor((1 - point.y() / point.w()) / 2 * _height));

    if (x < 0 || y < 0 || x >= _width || y >= _height) return false;

    // A light has a small box of its own around it, which must not count as hiding it
    Vector3 surface;
    hidden = locate(x, y, surface) && (surface - _origin).getLength() + 16 < (position - _origin).getLength();
    return true;
}

}
