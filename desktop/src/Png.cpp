// SPDX-License-Identifier: GPL-3.0-or-later
#include "Png.h"
#include "Project.h"
#include <QBuffer>
#include <QColorSpace>
#include <QThread>
#include <QtConcurrent/QtConcurrentMap>
#include <QtEndian>
#include <algorithm>
#include <cstring>
#include <zlib.h>

namespace moon {
namespace {
void write(QIODevice &out, QByteArrayView bytes) {
    if (out.write(bytes.data(),bytes.size())!=bytes.size()) fail(out.errorString());
}

void chunk(QIODevice &out, const char (&type)[5], QByteArrayView bytes) {
    char header[8], footer[4];
    qToBigEndian(quint32(bytes.size()),header);
    std::memcpy(header+4,type,4);
    auto crc=crc32(0,reinterpret_cast<const Bytef *>(type),4);
    if (!bytes.isEmpty()) crc=crc32(crc,reinterpret_cast<const Bytef *>(bytes.data()),uInt(bytes.size()));
    qToBigEndian(quint32(crc),footer);
    write(out,{header,8});
    if (!bytes.isEmpty()) write(out,bytes);
    write(out,{footer,4});
}

struct Band {
    int top=0, count=0;
    QByteArray compressed;
    uLong checksum=1;
    int length=0;
};

// Each compressor starts with an empty history. A sync flush ends its last
// block on a byte boundary without closing the stream. PNG decoders see a
// single RFC 1950 stream across consecutive IDAT chunks.
void compressRows(Band &band, const QImage &image, QImage::Format format, int channels) {
    const int rowBytes=image.width()*channels;
    // Large painted canvases use RGB32. Convert just the rows needed by this
    // compressor, including the preceding scanline used by the Up filter.
    const int first=std::max(0,band.top-1);
    QImage converted;
    if (image.format()!=format) {
        const QImage view(image.constScanLine(first),image.width(),band.top+band.count-first,
                          image.bytesPerLine(),image.format());
        converted=view.convertToFormat(format);
        if (converted.isNull()) return;
    }
    const auto &rgb=converted.isNull() ? image : converted;
    const int offset=converted.isNull() ? 0 : first;
    const int rawSize=(rowBytes+1)*band.count;
    QByteArray buffer(rawSize,Qt::Uninitialized);
    auto *row=reinterpret_cast<Bytef *>(buffer.data());
    for (int y=band.top;y<band.top+band.count;++y) {
        const auto *src=rgb.constScanLine(y-offset);
        // PNG Up compresses adjacent photo rows well. Each band reads its
        // predecessor from the immutable source, even across an IDAT boundary.
        if (y>0) {
            *row++=2;
            const auto *above=rgb.constScanLine(y-1-offset);
            for (int i=0;i<rowBytes;++i) row[i]=uchar(src[i]-above[i]);
        } else {
            *row++=1; // Sub for the first scanline.
            std::memcpy(row,src,channels);
            for (int i=channels;i<rowBytes;++i) row[i]=uchar(src[i]-src[i-channels]);
        }
        row+=rowBytes;
    }
    band.compressed.resize(qsizetype(compressBound(rawSize))+32);
    z_stream stream{};
    if (deflateInit2(&stream,3,Z_DEFLATED,-MAX_WBITS,8,Z_DEFAULT_STRATEGY)!=Z_OK) return;
    stream.next_in=reinterpret_cast<Bytef *>(buffer.data());
    stream.avail_in=uInt(rawSize);
    stream.next_out=reinterpret_cast<Bytef *>(band.compressed.data());
    stream.avail_out=uInt(band.compressed.size());
    const int status=deflate(&stream,Z_SYNC_FLUSH);
    const bool ok=status==Z_OK && stream.avail_in==0 && stream.avail_out>0;
    const auto written=stream.total_out;
    deflateEnd(&stream);
    if (ok) {
        band.compressed.resize(qsizetype(written));
        band.length=rawSize;
        band.checksum=adler32(1,reinterpret_cast<const Bytef *>(buffer.constData()),uInt(rawSize));
    }
}

// Keep the bitstream continuous across PNG chunks. Only the final write may
// contain padding. A compressed photograph never has to fit in a QString.
class Base64Sink final : public QIODevice {
    static constexpr qsizetype capacity=3*32768;
    QIODevice &target;
    QByteArray pending;
public:
    explicit Base64Sink(QIODevice &out) : target(out) {
        pending.reserve(capacity);
        open(WriteOnly|Unbuffered);
    }
    bool isSequential() const override { return true; }
    void flushBlock() {
        if (pending.isEmpty()) return;
        moon::write(target,pending.toBase64());
        pending.resize(0);
    }
private:
    qint64 readData(char *,qint64) override { return -1; }
    qint64 writeData(const char *data,qint64 count) override {
        qint64 done=0;
        while (done<count) {
            const qsizetype take=std::min<qint64>(capacity-pending.size(),count-done);
            pending.append(data+done,take);
            done+=take;
            if (pending.size()==capacity) flushBlock();
        }
        return count;
    }
};
} // namespace

void writePng(QIODevice &out, const QImage &image) {
    // Desaturated art backgrounds already have one display byte per pixel.
    // Keep them that way when embedding the full-size photograph in SVG.
    const bool gray=image.format()==QImage::Format_Grayscale8 && !image.colorSpace().isValid();
    const bool alpha=image.hasAlphaChannel();
    const int channels=gray ? 1 : alpha ? 4 : 3;
    const auto format=gray ? QImage::Format_Grayscale8 : alpha ? QImage::Format_RGBA8888 : QImage::Format_RGB888;
    const auto srgb=QColorSpace(QColorSpace::SRgb);
    QImage rgb=image;
    if (image.colorSpace().isValid() && image.colorSpace()!=srgb)
        rgb=image.convertedToColorSpace(srgb,format);
    else if (image.format()!=format && image.depth()!=32)
        rgb=image.convertToFormat(format); // Keep palette and monochrome metadata.
    if (rgb.isNull() || rgb.width()>(INT_MAX-1)/channels)
        fail(ui("图像为空或内存不足。","No image or insufficient memory."));
    write(out,{"\x89PNG\r\n\x1a\n",8});
    char header[13]={};
    qToBigEndian(quint32(rgb.width()),header);
    qToBigEndian(quint32(rgb.height()),header+4);
    header[8]=8;
    header[9]=gray ? 0 : alpha ? 6 : 2;
    chunk(out,"IHDR",{header,13});
    chunk(out,"sRGB",{"\0",1});
    chunk(out,"IDAT",{"\x78\x01",2});
    uLong adler=1;
    const int rows=std::max(1,(1024*1024)/(1+rgb.width()*channels));
    const int parallel=std::clamp(QThread::idealThreadCount(),1,8);
    for (int y=0;y<rgb.height();) {
        QList<Band> bands;
        while (y<rgb.height() && bands.size()<parallel) {
            auto &band=bands.emplaceBack();
            band.top=y;
            band.count=std::min(rows,rgb.height()-y);
            y+=band.count;
        }
        QtConcurrent::blockingMap(bands,[&](Band &band){ compressRows(band,rgb,format,channels); });
        for (const auto &band : std::as_const(bands)) {
            if (!band.length) fail(ui("PNG 压缩失败。","PNG compression failed."));
            adler=adler32_combine(adler,band.checksum,band.length);
            chunk(out,"IDAT",band.compressed);
        }
    }
    char trailer[6]={3,0}; // Final, empty fixed-Huffman block and zlib checksum.
    qToBigEndian(quint32(adler),trailer+2);
    chunk(out,"IDAT",{trailer,6});
    chunk(out,"IEND",{});
}

QByteArray encodePng(const QImage &image) {
    QBuffer buffer;
    if (!buffer.open(QIODevice::WriteOnly)) fail(buffer.errorString());
    writePng(buffer,image);
    return buffer.data();
}

void writePngHref(QXmlStreamWriter &writer, const QImage &image) {
    // The other attributes of the open element have already been serialized.
    // Only fixed ASCII and Base64 are written here, never user-supplied XML.
    if (auto *out=writer.device()) {
        write(*out," xlink:href=\"data:image/png;base64,");
        Base64Sink stream(*out);
        writePng(stream,image);
        stream.flushBlock();
        write(*out,"\"");
    } else {
        // A QString-backed writer has no byte device.
        writer.writeAttribute("xlink:href","data:image/png;base64,"+QString::fromLatin1(encodePng(image).toBase64()));
    }
}
} // namespace moon
