// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside namespace moon in Map.cpp.

namespace {
QString storedDem(const Project &p)
{
    QString path = p.json.value("terrain").toObject().value("dem_path").toString();
    if (path.isEmpty()) return {};
    path.replace('\\', '/');
    if (QDir::isRelativePath(path) && !p.filePath.isEmpty())
        path = QFileInfo(p.filePath).dir().filePath(path);
    return QFileInfo(path).isFile() ? path : QString{};
}

QString sibling(const QFileInfo &label, const QString &name)
{
    const QDir dir = label.dir();
    if (dir.exists(name)) return dir.filePath(name);
    for (const QString &candidate : dir.entryList(QDir::Files))
        if (name.compare(candidate, Qt::CaseInsensitive) == 0)
            return dir.filePath(candidate);
    return dir.filePath(name);
}
} // namespace

struct Elevation::Data {
    QFile image;
    const uchar *bytes = nullptr;
    std::unique_ptr<float, decltype(&mn_free)> npz{nullptr, mn_free};
    int rows = 0, columns = 0;
    double north = 0, west = 0, ppd = 0, scale = 1;
    bool bigEndian = false, global = false;
    std::array<double,12> shortRays;
    std::array<double,32> longRays;
    mutable std::once_flag maximumReady;
    mutable double ceiling = INFINITY;
    mutable std::unique_ptr<Limits[]> shadowLimits;

    bool boundedGrid() const
    {
        return !npz && ppd==16 && north==90 && west==0 && rows==2880 && columns==5760 && !bigEndian && scale==.0005;
    }

    std::optional<Limits> atLocation(double lat, double lon) const
    {
        if (!shadowLimits || !(std::abs(lat)<60 && std::abs(lon)<=360)) return {};
        // Measured from a point at least 1650 km from the centre, the remaining
        // directions lie within asin(d*sqrt(1.01)/1650). At latitude below 60°
        // their longitude is bounded by asin(2*d*sqrt(1.01)/1650). Including
        // the half-cell margin, d=24/80 km stays inside ±1°/3° latitude and
        // ±2°/6° longitude. Other points retain the global bound.
        const int row = std::clamp(int(90-lat),30,149);
        const int col = int(lon<0 ? lon+360 : lon)%360;
        return shadowLimits[360*row+col];
    }

    // Collect 1° tile maxima during the existing global height scan. Retain
    // two upper bounds per tile for the first 24 km and the full 80 km ray.
    double prepareLimits() const
    {
        constexpr int W=360,H=180;
        std::vector<qint16> high(W*H,-32768);
        for (int y=0; y<rows; ++y) {
            const auto *p = bytes+2*qsizetype(y)*columns;
            auto *top = high.data()+(y/16)*W;
            for (int col=0; col<W; ++col) {
                qint16 v=top[col];
                for (int dx=0; dx<16; ++dx) {
                    v = std::max(v,qFromLittleEndian<qint16>(p));
                    p+=2;
                }
                top[col]=v;
            }
        }
        auto limits = std::make_unique<Limits[]>(W*H);
        for (int y=30; y<150; ++y) for (int x=0; x<W; ++x) {
            qint16 nearby=-32768, all=-32768;
            for (int dy=-3; dy<=3; ++dy) for (int dx=-6; dx<=6; ++dx) {
                const auto h = high[(y+dy)*W+(x+W+dx)%W];
                all=std::max(all,h);
                if (std::abs(dx)<=2 && std::abs(dy)<=1) nearby=std::max(nearby,h);
            }
            limits[y*W+x]={radius+nearby*scale,radius+all*scale};
        }
        shadowLimits = std::move(limits);
        return radius+*std::max_element(high.cbegin(),high.cend())*scale;
    }

    // Compute the geometric progression once with the same arithmetic on
    // both CPUs. A ray grazing a slope must sample at the same distances.
    static double rayDistance(double first, int i, int steps)
    {
        if (!i) return first;
        if (i==steps-1) return 80.;
        return first*double(cv::pow(cv::softdouble(80/first),cv::softdouble(double(i)/(steps-1))));
    }

    explicit Data(const QString &path, MNTask *task = nullptr)
    {
        QFileInfo label(path);
        const auto ext = label.suffix().toLower();
        if (ext == "npz") {
            double meta[3]{};
            char error[1024]{};
            npz.reset(mn_read_npz_task(path.toUtf8().constData(), &rows, &columns, meta, task, error));
            if (!npz) fail(QString::fromUtf8(error));
            north = meta[0]; west = meta[1]; ppd = meta[2];
        } else {
            if (ext == "img") label = QFileInfo(sibling(label, label.completeBaseName()+".LBL"));
            if (label.suffix().toLower() != "lbl")
                fail(ui("请选择 LOLA 的 LBL / IMG 或 NPZ 高程数据。", "Select a LOLA LBL / IMG pair or an NPZ elevation file."));
            readPds(label);
        }
        if (!(ppd > 0 && std::isfinite(ppd) && scale > 0 && std::isfinite(west)
              && north > -90 && north <= 90 && rows / ppd <= north+90+1e-6
              && columns / ppd <= 360+1e-6))
            fail(ui("DEM 经纬度网格无效。", "Invalid DEM coordinates or resolution."));
        global = std::abs(columns / ppd - 360) < 1e-6;
        auto prepare = [this](auto &rays) {
            const double first = std::max(.01,degree*radius/ppd*.75);
            for (size_t i=0; i<rays.size(); ++i)
                rays[i] = rayDistance(first,int(i),int(rays.size()));
        };
        prepare(shortRays);
        prepare(longRays);
    }

    // Only the shadow renderer needs the exact maximum. Avoid scanning
    // large memory-mapped products, or a map used only for annotation.
    double maximumRadius() const
    {
        std::call_once(maximumReady,[this] {
            const qsizetype count = qsizetype(rows)*columns;
            if (npz) {
                if (count>64*1024*1024/qsizetype(sizeof(float))) return;
                float high = -INFINITY;
                for (qsizetype i=0; i<count; ++i) {
                    const float value = npz.get()[i];
                    if (!std::isfinite(value)) return;
                    high = std::max(high,value);
                }
                ceiling = radius+high;
                return;
            }
            if (count>64*1024*1024/2) { ceiling = radius+32768*scale; return; }
            if (boundedGrid()) {
                ceiling = prepareLimits();
                return;
            }
            qint16 high = -32768;
            if (bigEndian) {
                for (qsizetype i=0; i<count; ++i) high = std::max(high,qFromBigEndian<qint16>(bytes+2*i));
            } else {
                for (qsizetype i=0; i<count; ++i) high = std::max(high,qFromLittleEndian<qint16>(bytes+2*i));
            }
            ceiling = radius+high*scale;
        });
        return ceiling;
    }

    void readPds(const QFileInfo &label)
    {
        QString text = QString::fromLatin1(readFile(label.filePath(), 2*1024*1024));
        text.remove(QRegularExpression(R"(/\*.*?\*/)", QRegularExpression::DotMatchesEverythingOption));
        const QRegularExpression pattern(R"((?m)^\s*([\w^]+)\s*=\s*([^\r\n]+))");
        QHash<QString,QString> fields;
        auto matches = pattern.globalMatch(text);
        while (matches.hasNext()) {
            const auto match = matches.next();
            fields[match.captured(1)] = match.captured(2).trimmed().remove('"');
        }
        auto number = [&](const QString &key) {
            bool ok = false;
            double n = fields.value(key).simplified().section(' ', 0, 0).toDouble(&ok);
            if (!ok || !std::isfinite(n))
                fail(ui("DEM 标签字段无效", "Invalid DEM label field")+" · "+key);
            return n;
        };
        if (!fields.value("INSTRUMENT_ID").contains("LOLA") || fields.value("TARGET_NAME") != "MOON"
            || fields.value("MAP_PROJECTION_TYPE").replace('_', ' ') != "SIMPLE CYLINDRICAL"
            || fields.value("POSITIVE_LONGITUDE_DIRECTION") != "EAST"
            || std::abs(number("MAP_PROJECTION_ROTATION")) > 1e-9
            || !fields.value("COORDINATE_SYSTEM_NAME").contains("MEAN EARTH/POLAR AXIS OF DE421")
            || fields.value("UNIT") != "METER" || std::abs(number("OFFSET") - radius*1000) > 1
            || number("SAMPLE_BITS") != 16
            || (fields.value("SAMPLE_TYPE") != "LSB_INTEGER" && fields.value("SAMPLE_TYPE") != "MSB_INTEGER"))
            fail(ui("DEM 坐标系、投影、单位或位深与 LOLA DE421 不一致。",
                    "The DEM must be a 16-bit simple cylindrical LOLA DE421 product in metres."));
        const QString name = fields.value("^IMAGE");
        if (!name.endsWith(".img",Qt::CaseInsensitive) || name.contains(QRegularExpression(R"([/\\:()])")))
            fail(ui("DEM 必须使用同目录独立 IMG。", "The IMG file must be beside its label."));
        const double r = number("LINES"), c = number("LINE_SAMPLES");
        if (r < 2 || c < 2 || r > INT_MAX || c > INT_MAX || std::floor(r) != r || std::floor(c) != c)
            fail(ui("DEM 尺寸无效。", "Invalid DEM dimensions."));
        rows = int(r); columns = int(c);
        north = number("MAXIMUM_LATITUDE"); west = number("WESTERNMOST_LONGITUDE");
        ppd = number("MAP_RESOLUTION"); scale = number("SCALING_FACTOR")/1000;
        bigEndian = fields.value("SAMPLE_TYPE") == "MSB_INTEGER";
        const double south = number("MINIMUM_LATITUDE"), east = number("EASTERNMOST_LONGITUDE");
        const double span = east > west ? east-west : east-west+360;
        if (std::abs((north-south)*ppd-r) > 1e-4 || std::abs(span*ppd-c) > 1e-4)
            fail(ui("DEM 边界和分辨率不一致。", "DEM bounds and resolution disagree."));
        image.setFileName(sibling(label, name));
        if (!image.open(QIODevice::ReadOnly) || image.size() != qint64(rows)*columns*2
            || !(bytes = image.map(0, image.size())))
            fail(ui("IMG 文件无法读取或长度与标签不一致。", "The IMG file is unreadable or its size disagrees with its label."));
    }

    double longitudePixel(double lon) const
    {
        const double delta = lon-west;
        const double east = std::abs(delta)<360 ? delta : std::fmod(delta,360.);
        return (east < 0 ? east+360 : east)*ppd-.5;
    }

    double latitudePixel(double lat) const { return (north-lat)*ppd-.5; }

    double interpolate(double x, double y) const
    {
        if (!(y>=-.5 && y<=rows-.5) || !std::isfinite(x)) return NAN;
        if (!global) {
            if (x < -.5 || x > columns-.5) return NAN;
            x = std::clamp(x,0.,columns-1.);
        }
        y = std::clamp(y,0.,rows-1.);
        const double ix = std::floor(x), iy = std::floor(y);
        const double fx = x-ix, fy = y-iy;
        int a = int(ix), b = int(iy);
        if (a < 0) a += columns;
        if (a >= columns) a = 0;
        const int c = a+1 < columns ? a+1 : 0, d = std::min(b+1, rows-1);
        return (1-fy)*((1-fx)*at(b,a)+fx*at(b,c)) + fy*((1-fx)*at(d,a)+fx*at(d,c));
    }

    double at(int y, int x) const
    {
        const auto i = qsizetype(y)*columns+x;
        if (npz) return npz.get()[i];
        const auto addr = bytes + 2*i;
        return (bigEndian ? qFromBigEndian<qint16>(addr) : qFromLittleEndian<qint16>(addr))*scale;
    }
};

Elevation::Elevation(const QString &path, MNTask *task)
{
    if (path.isEmpty()) {
        static const auto basic = std::make_shared<const Data>(resource("LDEM_16.LBL"));
        data = basic;
    } else {
        data = std::make_shared<const Data>(path,task);
    }
}

Elevation::Elevation(const Project &p, MNTask *task)
{
    const QString path = storedDem(p);
    if (!path.isEmpty() && p.importedDem &&
        QFileInfo(p.importedDemPath).absoluteFilePath() == QFileInfo(path).absoluteFilePath())
        data = p.importedDem->data;
    else
        data = Elevation(path,task).data;
}

Elevation::Grid Elevation::grid() const
{
    return {data->bytes, data->npz.get(), data->rows, data->columns, data->north, data->west,
            data->ppd, data->scale, data->bigEndian, data->global, data->shortRays.data()};
}
double Elevation::resolutionKm() const { return degree*radius/data->ppd; }
double Elevation::pixelsPerDegree() const { return data->ppd; }

std::optional<Elevation::Limits> Elevation::rayLimits(double lat, double lon) const
{
    if (!data->boundedGrid()) return {};
    data->maximumRadius();
    return data->atLocation(lat,lon);
}

double Elevation::sample(double lat, double lon) const
{
    if (!std::isfinite(lat) || !std::isfinite(lon)) return NAN;
    return data->interpolate(data->longitudePixel(lon),data->latitudePixel(lat));
}

Vec Elevation::normal(double lat, double lon) const
{
    const double step = .5/data->ppd;
    double s,c,slat,clat;
    mn::stable::sincos(degree*lon,s,c);
    mn::stable::sincos(degree*lat,slat,clat);
    const Vec radial{clat*c,clat*s,slat}, east{-s,c,0};
    const auto &grid = *data;
    const double x = grid.longitudePixel(lon), y = grid.latitudePixel(lat);
    const double dy = (grid.interpolate(x,grid.latitudePixel(lat+step))-grid.interpolate(x,grid.latitudePixel(lat-step)))/resolutionKm();
    const double dx = (grid.interpolate(grid.longitudePixel(lon+step),y)-grid.interpolate(grid.longitudePixel(lon-step),y))
                    / (resolutionKm()*std::max(1e-6,clat));
    return (radial + east*(-dx) + radial.cross(east)*(-dy)).unit();
}

bool Elevation::shadow(Vec radial, double height, Vec sun, int steps) const
{
    const auto start = radial*(radius+height);
    double ceiling = data->maximumRadius(), localRadius = INFINITY;
    const double first = std::max(.01, resolutionKm()*.75);
    const auto *rays = steps==12 ? data->shortRays.data() : steps==32 ? data->longRays.data() : nullptr;
    for (int i=0; i<steps; ++i) {
        double distance = rays ? rays[i] : Data::rayDistance(first,i,steps);
        const Vec ray = start+sun*distance;
        const double length = std::sqrt(ray.dot(ray));
        if (length >= ceiling && ray.dot(sun) >= 0) break;
        if (distance<=24 && length>=localRadius) continue;
        const double lat=mn::stable::asin(ray.z/length)/degree, lon=mn::stable::atan2(ray.y,ray.x)/degree;
        if (length < radius + sample(lat,lon) - 1e-4) return true;
        if (i==0 && rays && length>=1650 && sun.dot(sun)<=1.01) {
            if (auto limits=data->atLocation(lat,lon)) {
                ceiling = limits->pathRadius;
                localRadius = limits->localRadius;
            }
        }
    }
    return false;
}

double heightKm(double lat, double lon)
{
    static const Elevation basic;
    return basic.sample(lat,lon);
}
