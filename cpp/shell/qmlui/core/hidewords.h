// 屏蔽词（对应 Python 版 Setting.ForbidWords + IsForbidCategory/Tag/Title）。
//
// 语义与 Python 的 navigation_widget.IsInFilter 逐条对齐：
//   * 分类 / 标签：按 [,，] 切分后**整体相等**命中（不是子串）；
//   * 标题：任一屏蔽词是标题的**子串**即命中；
//   * 三粒度各自有开关，默认只开「分类」（与 Python 默认值一致）。
//
// 与 Python 的差异（已知、刻意不做）：Python 侧会先做繁→简转换
// （tools/langconv.Converter('zh-hans')）再比对，C++ 没有等价库；这里用
// NFKC 规范化 + 小写折叠代替，覆盖全角/半角与大小写，不覆盖繁简。
#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

struct Comic;

namespace HideWords {

// ---- 词表与三粒度开关（落 ui.ini 的 ui/ 分组）----
QStringList Words();
void SetWords(const QStringList &words);
bool CategoryEnabled();
void SetCategoryEnabled(bool on);
bool TagEnabled();
void SetTagEnabled(bool on);
bool TitleEnabled();
void SetTitleEnabled(bool on);
// 重新从 ui.ini 读一遍（测试/外部改配置后用）
void Reload();

// ---- 纯函数（不读写配置）----
QString Normalize(const QString &text);
QStringList NormalizeWords(const QStringList &words);
QStringList SplitFields(const QString &text);
bool HasWord(const QStringList &normalizedWords, const QString &text, bool substring);
bool IsHiddenText(const QString &title, const QStringList &tags, const QString &category,
                  const QStringList &normalizedWords, bool byTitle, bool byTag, bool byCategory);

// ---- 用当前配置判定 ----
bool IsHidden(const Comic &c);
QVector<Comic> Filter(const QVector<Comic> &in);
int CountHidden(const QVector<Comic> &in);

}  // namespace HideWords
