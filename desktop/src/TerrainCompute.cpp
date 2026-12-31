// SPDX-License-Identifier: GPL-3.0-or-later
#include "TerrainCompute.h"
#include "Preferences.h"
#include "StableNumerics.hpp"
#include "Map.h"

#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>
#include <algorithm>
#ifdef MOON_TERRAIN_GPU
#include "TerrainComputeBackend.h"
#include <QColorSpace>
#include <QtConcurrent/QtConcurrentMap>
#include <QtEndian>
#include <limits>
#include <mutex>
#include <numeric>
#include <vector>
#endif

namespace moon {

uchar terrainAtlasGray(const Elevation &dem, const Camera &camera, Vec radial) {
    const double lat = mn::stable::asin(std::clamp(radial.z, -1., 1.))/degree;
    const double lon = mn::stable::atan2(radial.y, radial.x)/degree;
    const double height = dem.sample(lat, lon);
    if (!std::isfinite(height)) return 0;
    const Vec normal = dem.normal(lat, lon), sun = camera.axis(9);
    const double incidence = normal.dot(sun), emission = normal.dot(camera.axis(0));
    if (!(incidence > 0 && emission > 0) || dem.shadow(radial, height, sun, 12)) return 0;
    const double light = std::sqrt(std::clamp(2*incidence/(incidence+emission+1e-8), 0., 1.));
    return static_cast<uchar>(static_cast<float>(220*light));
}

namespace {
QString environmentMode() {
    const QString value = qEnvironmentVariable("MOONLABELER_COMPUTE").toLower();
    if (value == "metal") return "auto";
    return value == "cpu" || value == "auto" ? value : QString{};
}

#ifdef MOON_TERRAIN_GPU
struct Device {
    std::mutex init, render;
    bool attempted = false;
    std::shared_ptr<terrain::Backend> backend;

    std::shared_ptr<terrain::Backend> acquire() {
        std::lock_guard lock(init);
        if (!attempted) {
            attempted = true;
            try {
                backend = terrain::openDevice();
            } catch (const std::exception &error) {
                qWarning("Using CPU for terrain: %s", error.what());
            }
        }
        return backend;
    }

    void disable(const std::exception &error) {
        std::lock_guard lock(init);
        backend.reset();
        qWarning("Terrain GPU disabled, using CPU: %s", error.what());
    }
};

Device &device() {
    static Device state;
    return state;
}

QString probe() {
    const auto backend = device().acquire();
    return backend ? QString::fromStdString(backend->name) : QString{};
}

constexpr int stripRows = 64;

// Convert the bounded grid once per reference, keeping the original signed
// LOLA values until after interpolation. Large and incomplete DEMs stay on CPU.
std::unique_ptr<terrain::Dispatch> upload(terrain::Backend &backend, Elevation::Grid grid,
                                         int capacity, float &ceiling) {
    const int cells = grid.rows * grid.columns;
    std::unique_ptr<float[]> converted;
    const float *samples = grid.km;
    float highest;
    if (grid.km) {
        highest = grid.km[0];
        for (int i = 0; i < cells; ++i) {
            if (!std::isfinite(grid.km[i])) return {};
            highest = std::max(highest, grid.km[i]);
        }
    } else {
        converted.reset(new float[cells]);
        qint16 maximum = std::numeric_limits<qint16>::min();
        for (int i = 0; i < cells; ++i) {
            const auto *p = grid.bytes+2*i;
            const qint16 value = grid.bigEndian ? qFromBigEndian<qint16>(p) : qFromLittleEndian<qint16>(p);
            converted[i] = value;
            maximum = std::max(value, maximum);
        }
        highest = maximum;
        samples = converted.get();
    }
    ceiling = float(radius + highest*grid.scale);
    if (!std::isfinite(ceiling)) return {};
    return backend.prepare(samples, cells, capacity);
}

QImage render(terrain::Backend &backend, const Elevation &dem, const Camera &camera,
              int width, MNTask *task) {
    const auto grid = dem.grid();
    const int capacity = stripRows*width;
    float params[27] = {float(grid.rows), float(grid.columns), float(grid.north),
                        float(std::remainder(grid.west,360.)), float(grid.ppd), float(grid.scale), float(radius)};
    auto work = upload(backend, grid, capacity, params[7]);
    if (!work || mn_task_cancelled(task)) return {};
    for (int i = 0; i < 3; ++i) {
        params[8+i] = float(camera.g[9+i]);
        params[11+i] = float(camera.g[i]);
    }
    for (int i = 0; i < 12; ++i) params[14+i] = float(grid.shortRays[i]);

    QImage image(width, width, QImage::Format_RGBA8888);
    if (image.isNull()) return {};
    image.setColorSpace(QColorSpace::SRgb);
    auto *pixels = image.bits();
    const auto stride = image.bytesPerLine();
    std::vector<float> coords(6*capacity);
    std::vector<std::uint32_t> results(capacity);
    for (int top = 0; top < width; top += stripRows) {
        if (mn_task_cancelled(task)) return {};
        const int height = std::min(stripRows, width-top);
        QList<int> rows(height);
        std::iota(rows.begin(), rows.end(), 0);
        // For a full-disk atlas the valid part of each row is contiguous.
        // Track its span for independent CPU probes, avoiding GPU compaction.
        std::array<int, stripRows> first{}, counts{};
        QtConcurrent::blockingMap(rows, [&](int y) {
            auto *pos = coords.data()+6*y*width;
            for (int x = 0; x < width; ++x, pos += 6) {
                const auto radial = camera.inverse(QPointF(x, y+top));
                if (!radial) { pos[0] = 100; continue; }
                if (!counts[y]++) first[y] = x;
                const double lat = mn::stable::asin(std::clamp(radial->z, -1., 1.))/degree;
                const double lon = mn::stable::atan2(radial->y, radial->x)/degree;
                const double east = std::fmod(lon-grid.west, 360.);
                const double gx = (east < 0 ? east+360 : east)*grid.ppd-.5;
                const double gy = (grid.north-lat)*grid.ppd-.5;
                // Split base and fraction in double. Rounding an absolute
                // grid coordinate to float can otherwise alter SIFT features.
                const double ix = std::floor(gx), iy = std::floor(gy);
                pos[0] = float(lat); pos[1] = float(lon);
                pos[2] = float(ix); pos[3] = float(iy);
                pos[4] = float(gx-ix); pos[5] = float(gy-iy);
            }
        });
        if (mn_task_cancelled(task)) return {};
        const int count = width*height;
        params[26] = float(count);
        work->run(coords.data(), params, results.data(), count);
        if (mn_task_cancelled(task)) return {};
        auto cpu = [&](int x, int y) -> uchar {
            const auto radial = camera.inverse(QPointF(x, y+top));
            return radial ? terrainAtlasGray(dem, camera, *radial) : 0;
        };
        QtConcurrent::blockingMap(rows, [&](int y) {
            auto *scan = pixels+(y+top)*stride;
            for (int x = 0; x < width; ++x) {
                const auto value = results[y*width+x];
                const auto gray = value & 256 ? cpu(x,y) : uchar(value);
                scan[4*x] = scan[4*x+1] = scan[4*x+2] = gray;
                scan[4*x+3] = 255;
            }
        });

        // Independently verify four points spread through each occupied strip.
        const int valid = std::accumulate(counts.begin(), counts.end(), 0);
        for (int probe = 0; valid && probe < 4; ++probe) {
            int index = (valid-1)*probe/3, y = 0;
            while (index >= counts[y]) index -= counts[y++];
            const int x = first[y]+index;
            if (pixels[(y+top)*stride+4*x]!=cpu(x,y))
                throw std::runtime_error("Terrain shader failed CPU verification");
        }
    }
    return image;
}
#else
QString probe() { return {}; }
#endif
} // namespace

QString computeMode() {
    const auto override = environmentMode();
    if (!override.isEmpty()) return override;
    return preferences::computeMode();
}

QString terrainDevice() {
    return computeMode() == "cpu" ? QString{} : probe();
}

QImage tryTerrainGpu(const Elevation &dem, const Camera &camera, QSize size, MNTask *task) {
#ifdef MOON_TERRAIN_GPU
    const int width = size.width();
    if (width < 512 || width > 8192 || width != size.height() || camera.k || camera.k2) return {};
    const double center = (width-1)*.5;
    if (camera.m != Matrix{width*.47, 0, center, 0, width*.47, center}) return {};
    const auto grid = dem.grid();
    if (!grid.global || qint64(grid.rows)*grid.columns*sizeof(float) > 64*1024*1024 ||
        mn_task_cancelled(task) || computeMode() == "cpu") return {};
    auto &state = device();
    std::lock_guard lock(state.render);
    if (mn_task_cancelled(task)) return {};
    const auto backend = state.acquire();
    if (!backend) return {};
    try {
        return render(*backend, dem, camera, width, task);
    } catch (const std::exception &error) {
        state.disable(error);
    }
#else
    Q_UNUSED(dem)
    Q_UNUSED(camera)
    Q_UNUSED(size)
    Q_UNUSED(task)
#endif
    return {};
}

void showComputeSettings(QWidget *parent) {
    QDialog dialog(parent);
    dialog.setWindowTitle(ui("计算设置","Compute settings"));
    dialog.setMinimumWidth(420);
    auto *layout = new QVBoxLayout(&dialog);
    layout->setSpacing(12);
    auto label = [&](const QString &text) {
        auto *note = new QLabel(text);
        note->setTextFormat(Qt::PlainText);
        note->setWordWrap(true);
        note->setMaximumWidth(450);
        layout->addWidget(note);
        return note;
    };
    label(ui("计算方式","Compute mode"));
    auto *mode = new QComboBox;
    mode->setObjectName("computeMode");
    mode->addItem(ui("自动选择（推荐）","Automatic (recommended)"), "auto");
    mode->addItem(ui("仅 CPU · 关闭 GPU","CPU only · Disable GPU"), "cpu");
    mode->setCurrentIndex(mode->findData(computeMode()));
    const bool locked = !environmentMode().isEmpty();
    mode->setEnabled(!locked);
    layout->addWidget(mode);
    auto *info = label({});
    auto refresh = [mode,info] {
        if (mode->currentData() == "cpu") {
            info->setText(ui("CPU · GPU 加速已关闭","CPU · GPU acceleration is off"));
            return;
        }
        const auto name = probe();
        info->setText(name.isEmpty()
            ? ui("未找到可用 GPU。使用 CPU。","No GPU available. Using the CPU.")
            : ui("可用设备：%1\n加速高程与阴影参考，其余步骤使用 CPU。",
                 "Available device: %1\nThe GPU shades full-disk terrain references. Other steps use the CPU.").arg(name));
    };
    QObject::connect(mode, &QComboBox::currentIndexChanged, &dialog, refresh);
    refresh();
    label(ui("设置保存在本机，下次计算生效。GPU 不可用时自动改用 CPU。",
             "This local setting applies to the next calculation. The CPU takes over if the GPU is unavailable."));
    auto *buttons = new QDialogButtonBox;
    if (locked) {
        label(ui("当前由 MOONLABELER_COMPUTE 环境变量指定，界面设置暂不生效。",
                 "MOONLABELER_COMPUTE overrides the local setting."));
        buttons->addButton(QDialogButtonBox::Close)->setText(ui("关闭","Close"));
    } else {
        buttons->addButton(QDialogButtonBox::Save)->setText(ui("保存","Save"));
        buttons->addButton(QDialogButtonBox::Cancel)->setText(ui("取消","Cancel"));
        QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    }
    layout->addWidget(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() == QDialog::Accepted && !locked) {
        QSettings settings;
        settings.setValue("compute/mode", mode->currentData());
        settings.sync();
    }
}
} // namespace moon
