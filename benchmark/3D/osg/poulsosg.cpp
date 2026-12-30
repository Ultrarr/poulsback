// SPDX-FileCopyrightText: 2026 ishad0w and the poulsback contributors
// SPDX-License-Identifier: MIT

#include <osg/Light>
#include <osg/Material>
#include <osg/Version>
#include <osgDB/FileNameUtils>
#include <osgDB/ReadFile>
#include <osgViewer/Viewer>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include <osgViewer/api/X11/GraphicsWindowX11>
#include <X11/Xatom.h>

namespace
{
using Clock = std::chrono::steady_clock;
constexpr double duration = 16.0;

struct Shot {
    const char *file;
    osg::Vec3d eye, target;
    double fov, swing;
};

const Shot shots[] = {
    {"Viking.osgb", {1.9, 1.85, 1.95}, {0, 0, .32}, 41, .60},
    {"Tokyo.osgb", {505, -935, 372}, {-75, 15, -40}, 39, .75},
    // Stay on the open side of the balcony railing.
    {"Bonza.osgb", {-110, 641, 1103}, {-709, -58, 712}, 62, .09},
};

void pose(osgViewer::Viewer &viewer, const Shot &shot, double seconds)
{
    const double phase = 2 * osg::PI * seconds / duration;
    osg::Vec3d offset = shot.eye - shot.target;
    offset = offset * osg::Matrixd::rotate(shot.swing * std::sin(phase), 0, 0, 1);
    offset.z() *= 1 + .12 * std::sin(2 * phase);
    viewer.getCamera()->setViewMatrixAsLookAt(shot.target + offset, shot.target, {0, 0, 1});

    // A directional light in world space. Rotate independently of the camera.
    viewer.getLight()->setPosition(osg::Vec4(std::cos(phase), std::sin(phase), .65, 0));
}

bool setup(osgViewer::Viewer &viewer, const Shot &shot, osg::Node *scene, int width, int height)
{
    osg::ref_ptr<osg::GraphicsContext::Traits> traits = new osg::GraphicsContext::Traits;
    traits->readDISPLAY();
    traits->setUndefinedScreenDetailsToDefaultScreen();
    const bool fullscreen = width == 0;
    if (fullscreen) {
        auto *wsi = osg::GraphicsContext::getWindowingSystemInterface();
        if (!wsi)
            return false;
        unsigned w = 0, h = 0;
        wsi->getScreenResolution(*traits, w, h);
        if (!w || !h)
            return false;
        width = w;
        height = h;
    }
    traits->windowName = std::string("poulsosg - ") + shot.file;
    traits->width = width;
    traits->height = height;
    traits->windowDecoration = !fullscreen;
    traits->supportsResize = false;
    traits->doubleBuffer = true;
    traits->vsync = false;
    traits->depth = 16;
    osg::ref_ptr<osg::GraphicsContext> window = osg::GraphicsContext::createGraphicsContext(traits);
    auto *x11 = dynamic_cast<osgViewer::GraphicsWindowX11 *>(window.get());
    if (!x11 || !x11->getWindow())
        return false;

    // Set both hints before realize() maps the window. The WM decides whether to bypass.
    if (fullscreen) {
        Display *dpy = x11->getDisplay();
        Window win = x11->getWindow();
        const Atom full = XInternAtom(dpy, "_NET_WM_STATE_FULLSCREEN", False);
        const unsigned long bypass = 1;
        XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_STATE", False), XA_ATOM, 32,
                        PropModeReplace, reinterpret_cast<const unsigned char *>(&full), 1);
        XChangeProperty(dpy, win, XInternAtom(dpy, "_NET_WM_BYPASS_COMPOSITOR", False), XA_CARDINAL,
                        32, PropModeReplace, reinterpret_cast<const unsigned char *>(&bypass), 1);
    }

    viewer.setThreadingModel(osgViewer::Viewer::SingleThreaded);
    viewer.setReleaseContextAtEndOfFrameHint(false);
    auto *camera = viewer.getCamera();
    camera->setGraphicsContext(window);
    camera->setViewport(0, 0, width, height);
    camera->setClearColor(osg::Vec4(.60, .75, .86, 1));
    const double aspect = double(width) / height;
    const double scale = std::max(1., (4. / 3.) / aspect);
    const double fov = 2 * std::atan(scale * std::tan(shot.fov * osg::PI / 360));
    camera->setProjectionMatrixAsPerspective(fov * 180 / osg::PI, aspect, .01, 10000);

    viewer.setLightingMode(osg::View::SKY_LIGHT);
    viewer.getLight()->setAmbient(osg::Vec4(.31, .32, .36, 1));
    viewer.getLight()->setDiffuse(osg::Vec4(.85, .78, .67, 1));
    auto *material = new osg::Material;
    material->setColorMode(osg::Material::AMBIENT_AND_DIFFUSE);
    auto *state = scene->getOrCreateStateSet();
    state->setMode(GL_LIGHTING, osg::StateAttribute::ON);
    state->setAttributeAndModes(material, osg::StateAttribute::ON);
    viewer.setSceneData(scene);
    viewer.realize();
    if (!viewer.isRealized())
        return false;

    XWindowAttributes actual;
    if (!XGetWindowAttributes(x11->getDisplay(), x11->getWindow(), &actual))
        return false;
    if (actual.width != width || actual.height != height) {
        std::fprintf(stderr, "poulsosg: requested %dx%d, got %dx%d\n", width, height, actual.width,
                     actual.height);
        return false;
    }
    return true;
}

int measure(osgViewer::Viewer &viewer, const Shot &shot)
{
    pose(viewer, shot, 0);
    for (int i = 0; i < 3 && !viewer.done(); ++i)
        viewer.frame(0);
    if (viewer.done() || !glGetString(GL_RENDERER) || glGetError() != GL_NO_ERROR) {
        std::fprintf(stderr, "poulsosg: cannot render warm-up frames\n");
        return 1;
    }
    const auto *vp = viewer.getCamera()->getViewport();
    std::printf("OSG %s, GL %s, renderer %s, viewport %.0fx%.0f\n", osgGetVersion(),
                glGetString(GL_VERSION), glGetString(GL_RENDERER), vp->width(), vp->height());

    std::vector<double> times;
    times.reserve(8192);
    double elapsed = 0;
    const auto start = Clock::now();
    while (elapsed < duration) {
        pose(viewer, shot, elapsed);
        viewer.frame(elapsed);
        if (viewer.done()) {
            std::fprintf(stderr, "poulsosg: window closed before the end of the run\n");
            return 1;
        }
        const double now = std::chrono::duration<double>(Clock::now() - start).count();
        times.push_back((now - elapsed) * 1000);
        elapsed = now;
    }
    if (glGetError() != GL_NO_ERROR || times.size() < 2) {
        std::fprintf(stderr, "poulsosg: GL error or insufficient frames\n");
        return 1;
    }

    std::sort(times.begin(), times.end());
    const auto n = times.size();
    const double median = (times[(n - 1) / 2] + times[n / 2]) / 2;
    std::printf("%zu frames in %.3f seconds = %.3f FPS\n", n, elapsed, n / elapsed);
    std::printf("{\"poulsosg_summary\":{\"scene\":\"%s\",\"frames\":%zu,\"seconds\":%.6f,"
                "\"fps\":%.3f,\"median_ms\":%.3f,\"p99_ms\":%.3f,\"max_ms\":%.3f}}\n",
                shot.file, n, elapsed, n / elapsed, median, times[n - 1 - n / 100], times.back());
    return 0;
}
} // namespace

int main(int argc, char **argv)
{
    int width = 0, height = 0;
    char tail;
    if (argc != 3 || (std::string(argv[2]) != "-fullscreen" &&
                      (std::sscanf(argv[2], "%5dx%5d%c", &width, &height, &tail) != 2 ||
                       width <= 0 || height <= 0))) {
        std::fprintf(stderr, "usage: poulsosg SCENE.osgb WIDTHxHEIGHT|-fullscreen\n");
        return 2;
    }
    for (const auto &shot : shots) {
        if (osgDB::getSimpleFileName(argv[1]) != shot.file)
            continue;
        osg::ref_ptr<osg::Node> scene = osgDB::readRefNodeFile(argv[1]);
        if (!scene) {
            std::fprintf(stderr, "poulsosg: cannot load %s\n", argv[1]);
            return 1;
        }
        osgViewer::Viewer viewer;
        if (!setup(viewer, shot, scene, width, height)) {
            std::fprintf(stderr, "poulsosg: cannot open graphics window\n");
            return 1;
        }
        return measure(viewer, shot);
    }
    std::fprintf(stderr, "poulsosg: unknown scene %s\n", argv[1]);
    return 2;
}
