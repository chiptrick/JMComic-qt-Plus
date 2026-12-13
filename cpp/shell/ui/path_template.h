// 下载保存路径模板（作品名 / 作者名 / 作者目录 / 文件名模板）。
//
// 模板是一段带占位符的相对路径，例如：
//   {author}/{album}/{chapter}      ← 作者目录
//   {album}/{chapter}               ← 默认
//   {album}_{chapterId}             ← 需要唯一性时
// 文件名模板：{index}（5 位补零）、{index:3}（自定义位数）、{chapter}。
//
// 安全约束（模板是用户输入，必须当成不可信数据）：
//   * 绝对路径、".." 段一律拒绝（Validate 返回 false / RenderDir 返回空串）；
//   * 每个渲染出来的段都过 SanitizeSegment：非法字符替换成 '_'，去掉结尾的
//     点与空格（Windows 不允许），超长截断；
//   * 渲染后为空的段直接丢弃，绝不产生空目录名。
#pragma once

#include <QString>
#include <QStringList>

namespace PathTemplate {

struct Vars {
    QString album;
    QString albumId;
    QString author;
    QString chapter;
    QString chapterId;
    int index = 1;   // 文件序号（1 起）
};

QString DefaultDirTemplate();    // "{album}/{chapter}"
QString DefaultFileTemplate();   // "{index}"
QStringList Placeholders();

// 把任意文本洗成安全的单层目录/文件名片段（可能返回空串）
QString SanitizeSegment(const QString &segment);
// 渲染单个段（不含分隔符）
QString RenderSegment(const QString &tpl, const Vars &v);
// 渲染成相对目录（'/' 分隔）。模板非法或渲染后为空 → 返回空串，调用方必须回退默认布局。
QString RenderDir(const QString &tpl, const Vars &v);
// 渲染文件名（不含扩展名）。为空 → 调用方回退默认序号。
QString RenderFileName(const QString &tpl, const Vars &v);
// 模板合法性：不允许绝对路径、".."、未知占位符、超长
bool Validate(const QString &tpl, QString *err = nullptr);

}  // namespace PathTemplate
