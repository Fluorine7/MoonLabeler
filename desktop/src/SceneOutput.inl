// SPDX-License-Identifier: GPL-3.0-or-later
// Leaders and markers are separate from lettering so changing text opacity
// neither dims a crater rim nor affects the photo layer.

bool markerVisible(const Label &label) {
    return label.landing || (!label.caption->art && !(label.pathLabel && label.curved));
}

double leaderWidth(const Label &label) { return std::max(1.2,label.fontSize*.035); }
double rimWidth(const Label &label) { return std::max(1.2,label.fontSize*.045); }
double dotRadius(const Label &label) { return std::max(2.5,label.fontSize*.06); }

bool markerIntersects(const Label &label, const QRectF &view) {
    // A leader can cross the viewport with both ends outside. Include the
    // stroke before testing it, even for a horizontal or vertical line.
    const double pad = std::max(5.,label.fontSize*.3);
    auto reaches = [&](const QRectF &r) {
        return view.intersects(r.adjusted(-pad,-pad,pad,pad));
    };
    return reaches({label.anchor,QSizeF(0,0)}) ||
           (!label.rim.isEmpty() && reaches(label.rim.controlPointRect())) ||
           (!label.leader.isNull() && reaches(QRectF(label.leader.p1(),label.leader.p2()).normalized()));
}

QPainterPath markerPath(const Label &label) {
    if (!label.landing) return label.rim;
    QPainterPath cross;
    const double r = std::max(3.,label.fontSize*.22);
    for (QPointF delta : {QPointF(r,0),QPointF(0,r)}) {
        cross.moveTo(label.anchor-delta);
        cross.lineTo(label.anchor+delta);
    }
    return cross;
}

void paintMarker(QPainter &p, const Label &label) {
    if (!markerVisible(label)) return;
    const auto &c = *label.caption;
    if (!label.leader.isNull()) {
        p.setPen(QPen(c.line,leaderWidth(label)));
        p.drawLine(label.leader);
    }
    if (label.landing || !label.rim.isEmpty()) {
        p.strokePath(markerPath(label),QPen(c.line,rimWidth(label)));
    } else {
        p.setPen(Qt::NoPen);
        p.setBrush(c.face);
        p.drawEllipse(label.anchor,dotRadius(label),dotRadius(label));
    }
}

void paintInk(QPainter &p, const Caption &c, const QPainterPath &path) {
    p.strokePath(path,QPen(c.halo,c.haloWidth,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    if (c.faceWidth>0) p.strokePath(path,QPen(c.face,c.faceWidth,Qt::SolidLine,Qt::RoundCap,Qt::RoundJoin));
    p.fillPath(path,c.face);
}

void retainPreview(const Label &label, const QImage &bitmap, int pixels) {
    const auto &c = *label.caption;
    const double shrink = std::min(1.,std::sqrt(double(pixels)/(bitmap.width()*bitmap.height())));
    const int w = std::clamp(int(bitmap.width()*shrink),1,pixels);
    const int h = std::clamp(int(bitmap.height()*shrink),1,pixels/w);
    if (c.previewCurved == label.curved && c.preview.width() >= w && c.preview.height() >= h) return;
    c.previewCurved = label.curved;
    if (bitmap.size() == QSize(w,h)) {
        c.preview = bitmap; // implicit sharing with small cached captions
    } else {
        c.preview = QImage(w,h,bitmap.format());
        if (c.preview.isNull()) return;
        QPainter reduced(&c.preview);
        reduced.setCompositionMode(QPainter::CompositionMode_Source);
        reduced.setRenderHint(QPainter::SmoothPixmapTransform);
        reduced.drawImage(c.preview.rect(),bitmap);
    }
}

QImage rasterText(const Label &label, QSize size, const QPointF *exportOrigin=nullptr) {
    const auto &shape=shapeOf(label);
    QImage bitmap(size,QImage::Format_ARGB32_Premultiplied);
    if (bitmap.isNull()) return {};
    bitmap.fill(Qt::transparent);
    QPainter layer(&bitmap);
    layer.setRenderHint(QPainter::Antialiasing);
    if (exportOrigin) {
        layer.translate(label.position-*exportOrigin);
    } else {
        layer.scale(size.width()/shape.box.width(),size.height()/shape.box.height());
        layer.translate(-shape.box.topLeft());
    }
    paintInk(layer,*label.caption,shape.ink);
    layer.end();
    return bitmap;
}

// Cache at the actual subpixel position after supersampling. Keeping the
// much larger source for every caption evicts a whole view on each repaint.
QImage sampleText(const QImage &bitmap, const QRectF &screen, const QRect &rect) {
    if (bitmap.isNull()) return {};
    // The raster engine advances a fixed-point horizontal sample coordinate
    // from the left edge. Cropping before filtering can change its low bits
    // along long names. Match the complete blit, then retain only visible pixels.
    const auto full=screen.toAlignedRect();
    QImage sampled(full.size(),bitmap.format());
    if (sampled.isNull()) return {};
    sampled.fill(Qt::transparent);
    QPainter resample(&sampled);
    resample.setRenderHints(QPainter::Antialiasing|QPainter::SmoothPixmapTransform);
    resample.drawImage(screen.translated(-full.topLeft()),bitmap,bitmap.rect());
    resample.end();
    return full==rect ? sampled : sampled.copy(rect.translated(-full.topLeft()));
}

QPixmap cacheText(const Lettering &shape, QImage image, double density, const QRectF &screen,
                  const QRect &pixels, const QRect &source = {}) {
    auto pixmap=QPixmap::fromImage(std::move(image));
    shape.displayed.reset();
    if (shape.key.isValid()) QPixmapCache::remove(shape.key);
    shape.key=QPixmapCache::insert(pixmap);
    shape.density=density;
    shape.screenBounds=screen;
    shape.sampledPixels=pixels;
    shape.sourceRect=source;
    return pixmap;
}

double captionDensity(double scale, double limit) {
    return std::min(limit,std::exp2(std::ceil(std::log2(scale*2))));
}

// A widget, its offscreen tool background and a grab can differ by an
// integer device-pixel translation. Only reuse a clipped glyph if its exact
// sampling phase and scale and all newly exposed pixels still match.
bool coversView(const Lettering &shape, QRectF screen, QRect pixels, QPoint &offset) {
    if (shape.screenBounds.isEmpty()) return false;
    offset=(screen.topLeft()-shape.screenBounds.topLeft()).toPoint();
    return shape.screenBounds.translated(offset)==screen &&
           shape.sampledPixels.translated(offset).contains(pixels);
}

void paintText(QPainter &p, const Label &label, bool exporting, bool inMotion, int previewPixels,
               const QRectF &exposed, double opacity) {
    const auto &shape = shapeOf(label);
    const auto &c = *label.caption;
    if (shape.ink.isEmpty()) return;
    // The export worker only reads the original paths. Never construct a
    // QPixmap or touch the UI's preview cache on this thread.
    if (exporting) {
        const QPointF origin(std::floor(label.bounds.left()),std::floor(label.bounds.top()));
        const double width=std::ceil(label.bounds.right())-origin.x();
        const double height=std::ceil(label.bounds.bottom())-origin.y();
        if (width>=1 && height>=1 && width*height<=16000000 && width<=32767 && height<=32767) {
            auto bitmap=rasterText(label,{int(width),int(height)},&origin);
            if (bitmap.isNull()) fail(ui("内存不足。","Insufficient memory."));
            pixels::attenuate(bitmap,pixels::alpha(opacity));
            p.drawImage(origin,bitmap);
        } else {
            p.save();
            p.setOpacity(opacity*p.opacity());
            p.translate(label.position);
            paintInk(p,c,shape.ink);
            p.restore();
        }
        return;
    }
    const auto transform = p.deviceTransform();
    const double scale = std::max(1e-4,std::hypot(transform.m11(),transform.m12()));
    const auto box = shape.box;
    const double limit = std::sqrt((inMotion ? previewPixels : 1000000.)/(box.width()*box.height()));
    QPixmap cached;
    const auto lookup=[&] {
        if (const auto current=shape.displayed.lock()) {
            cached=*current;
            return true;
        }
        return QPixmapCache::find(shape.key,&cached);
    };
    const auto screen = transform.mapRect(label.bounds);
    QPoint offset;
    const auto paintScreen = [&] {
        if (!shape.sourceRect.isEmpty()) {
            // Same origin, scale, opacity and filtering as the uncropped pixmap.
            p.drawPixmap(label.bounds,cached,shape.sourceRect);
            return;
        }
        p.save();
        p.setRenderHint(QPainter::SmoothPixmapTransform,false);
        p.drawPixmap(transform.inverted().mapRect(QRectF(shape.sampledPixels.translated(offset))),cached,cached.rect());
        p.restore();
    };
    if (coversView(shape,screen,transform.mapRect(label.bounds.intersected(exposed)).toAlignedRect(),offset)
        && lookup()) {
        paintScreen();
        return;
    }
    // While navigating, reuse the last render at any zoom. Do not allow new
    // low-density pixmaps to evict, or stand in for, the final quality cache.
    if (inMotion && shape.screenBounds.isEmpty() && lookup()) {
        p.drawPixmap(label.bounds,cached,cached.rect());
        return;
    }
    if (inMotion && c.previewCurved == label.curved && !c.preview.isNull()) {
        p.drawImage(label.bounds,c.preview,c.preview.rect());
        return;
    }
    // Beyond the one-megapixel cap, a higher zoom still requests exactly
    // the same bitmap. Apply the cap to the reuse threshold as well.
    if (!inMotion && shape.screenBounds.isEmpty() &&
        std::min(scale*1.5,limit) <= shape.density && shape.density <= scale*6 &&
        lookup()) {
        p.drawPixmap(label.bounds,cached,cached.rect());
        return;
    }
    // Composite the face and halo together before applying opacity.
    const double density=captionDensity(scale,limit);
    const double width=std::ceil(box.width()*density);
    const double height=std::ceil(box.height()*density);
    if (!(width>=1 && height>=1 && width*height<=16000000 && width<=32767 && height<=32767)) {
        p.save();
        p.translate(label.position);
        paintInk(p,c,shape.ink);
        p.restore();
        return;
    }
    auto bitmap=rasterText(label,{int(width),int(height)});
    if (bitmap.isNull()) fail(ui("内存不足。","Insufficient memory."));
    retainPreview(label,bitmap,previewPixels);
    if (inMotion) {
        p.drawImage(label.bounds,bitmap,bitmap.rect());
        return;
    }
    QRectF sampledAt;
    if (p.paintEngine()->type()==QPaintEngine::Raster && transform.type()<=QTransform::TxScale &&
        transform.m11()>0 && transform.m22()>0 && screen.width()*screen.height()*2<width*height) {
        auto sampled=sampleText(bitmap,screen,screen.toAlignedRect());
        if (!sampled.isNull()) {
            bitmap=std::move(sampled);
            sampledAt=screen;
        }
    }
    cached=cacheText(shape,std::move(bitmap),density,sampledAt,sampledAt.toAlignedRect());
    offset={};
    if (!sampledAt.isEmpty()) paintScreen();
    else p.drawPixmap(label.bounds,cached,cached.rect());
}

QString number(double value) { return QString::number(std::abs(value)<.0005 ? 0 : value,'f',3); }
QString location(QPointF point) { return number(point.x())+' '+number(point.y()); }

void stroke(QXmlStreamWriter &w, const QString &color, double width) {
    w.writeAttribute("stroke",color);
    w.writeAttribute("stroke-width",number(width));
    w.writeAttribute("stroke-linejoin","round");
}

void writeMarker(QXmlStreamWriter &w, const Label &label) {
    if (!markerVisible(label)) return;
    const auto &c=*label.caption;
    auto path = [&](const QString &group, const QString &commands, double width) {
        w.writeEmptyElement("path");
        w.writeAttribute("class",group);
        w.writeAttribute("d",commands);
        w.writeAttribute("fill","none");
        stroke(w,c.line.name(),width);
    };
    if (!label.leader.isNull())
        path("leader","M "+location(label.leader.p1())+" L "+location(label.leader.p2()),leaderWidth(label));
    if (label.landing || !label.rim.isEmpty()) {
        const auto mark = markerPath(label);
        QString commands;
        for (int i=0; i<mark.elementCount(); ++i) {
            const auto e=mark.elementAt(i);
            commands += (e.isMoveTo() ? " M " : " L ") + location(e);
        }
        path(label.landing ? "landing-marker" : "crater-outline",commands,rimWidth(label));
    } else {
        w.writeEmptyElement("circle");
        w.writeAttribute("cx",number(label.anchor.x()));
        w.writeAttribute("cy",number(label.anchor.y()));
        w.writeAttribute("r",number(dotRadius(label)));
        w.writeAttribute("fill",c.face.name());
    }
}

void writeText(QXmlStreamWriter &w, const Label &label, int index, double opacity) {
    const auto &c=*label.caption;
    const auto &shape=shapeOf(label);
    const QString id=QString("label-text-%1").arg(index);
    w.writeStartElement("g");
    w.writeAttribute("class","caption");
    w.writeAttribute("data-feature",label.id);
    w.writeAttribute("opacity",QString::number(opacity,'f',6));
    QString family=labelFamily(c.serif);
    if (!c.requested.isEmpty()) {
        QString name=c.requested;
        name.replace("\\","\\\\").replace("'","\\'");
        family="'"+name+"', "+family;
    }
    w.writeAttribute("font-kerning","none");
    w.writeAttribute("font-variant-ligatures","none");
    // Keep a single editable text element for the halo and its overlaid face.
    // SVG 1.1 readers need no textPath or paint-order support.
    auto writeRun = [&](const TextRun &run, const QString &textId) {
        w.writeStartElement("g");
        stroke(w,c.halo.name(),c.haloWidth);
        w.writeAttribute("fill-opacity","0");
        w.writeStartElement("text");
        w.writeAttribute("id",textId);
        w.writeAttribute("xml:space","preserve");
        w.writeAttribute("fill",c.face.name());
        w.writeAttribute("font-family",family);
        w.writeAttribute("font-weight",c.font.bold() ? "bold" : "normal");
        w.writeAttribute("font-size",QString::number(run.size));
        QPointF origin = shape.positioned ? QPointF() : label.position+run.baseline;
        if (c.font.italic())
            w.writeAttribute("transform","matrix(1 0 -0.2 1 "+number(.2*origin.y())+" 0)");
        // A single editable text node, with explicit grapheme positions to
        // preserve spacing in viewers using a substitute font. Keep complex
        // clusters together instead of forcing the position of each mark.
        const bool clusters=!shape.positioned && shape.runs.size()>1 &&
                            std::any_of(shape.runs.cbegin(),shape.runs.cend(),[](const TextRun &r){
                                return r.text.size()>1;
                            });
        QStringList xs;
        if (shape.positioned || clusters) xs << number(origin.x());
        else for (const auto &span : shape.runs) xs << number(label.position.x()+span.baseline.x());
        w.writeAttribute("x",xs.join(' '));
        w.writeAttribute("y",number(origin.y()));
        if (clusters) {
            for (const auto &span : shape.runs) {
                w.writeStartElement("tspan");
                w.writeAttribute("x",number(label.position.x()+span.baseline.x()));
                w.writeCharacters(span.text);
                w.writeEndElement();
            }
        } else w.writeCharacters(shape.positioned ? run.text : label.text);
        w.writeEndElement(); // text
        w.writeEndElement(); // halo
        w.writeEmptyElement("use");
        w.writeAttribute("xlink:href","#"+textId);
        if (c.faceWidth>0) stroke(w,c.face.name(),c.faceWidth);
        else w.writeAttribute("stroke","none");
    };
    if (shape.positioned) {
        w.writeStartElement("g");
        w.writeAttribute("id",id);
        w.writeAttribute("aria-label",label.text);
        int i = 0;
        for (const auto &run : shape.runs) {
            w.writeStartElement("g");
            w.writeAttribute("transform","translate("+location(label.position+run.baseline)+") rotate("+number(run.angle)+")");
            writeRun(run,id+"-glyph-"+QString::number(i++));
            w.writeEndElement();
        }
        w.writeEndElement();
    } else if (!shape.runs.isEmpty()) writeRun(shape.runs.front(),id);
    w.writeEndElement();
}
