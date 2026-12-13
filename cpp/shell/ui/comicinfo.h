// ComicInfo.xml 生成（Kavita / Komga 等漫画阅读器认的元数据文件）。
//
// 纯字符串生成 + 原子写盘，不依赖任何 XML 库；转义只处理 XML 1.0 需要的
// 五个实体，并剔除 XML 1.0 不允许的控制字符（否则阅读器会直接报解析失败）。
#pragma once

#include <QString>
#include <QStringList>

namespace ComicInfo {

struct Data {
    QString title;       // <Title>：章节名
    QString series;      // <Series>：作品名
    QString writer;      // <Writer>：作者
    QString summary;     // <Summary>：简介
    QStringList tags;    // <Tags>：逗号分隔
    int number = 0;      // <Number>：章节序号（0 = 不写）
    int pageCount = 0;   // <PageCount>
    QString web;         // <Web>
};

QString Escape(const QString &text);
// 完整 XML 文本（含声明与根元素）。空字段不写对应标签。
QString Build(const Data &d);
// 写 <dir>/ComicInfo.xml；失败时 err 给出原因，磁盘上不留半成品
bool Write(const QString &dir, const Data &d, QString *err = nullptr);

}  // namespace ComicInfo
