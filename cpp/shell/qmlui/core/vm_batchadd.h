// 批量下载（QML 单例 BatchAdd）：JM 号文本导入 / 4 种格式导出 / 批量入队。
//
// 与 Python 版 download_some_view.py 的对应关系：
//   * 导入  DownloadSomeEditView.Save：按行取 `jm(\d+)`（大小写不敏感），去重后截断到 1000。
//           这里额外接受「纯数字」token，让 4 种导出格式里的「纯 id」也能原样导回。
//   * 导出  ShowOutputJMInfo 的 4 种 mode：id / jm+id / id+标题 / jm+id+标题。
//   * 入队  Download()：只对「拿到章节」的作品入队，与 Python 的 epsLen > 0 判定一致。
//
// 作品信息走 JmApi::FetchAlbum（单通道排队），AlbumReady 按 id 精确匹配：
// 详情页也在监听同一个信号，因此这里必须按 id 过滤，不能按到达顺序认领。
#pragma once

#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QVector>

class BatchAddVm : public QObject
{
    Q_OBJECT
    // [{id, title, chapterCount, state, stateName, error}]
    //   state: 0 待取信息 / 1 取信息中 / 2 可下载 / 3 失败 / 4 没有章节
    Q_PROPERTY(QVariantList items READ items NOTIFY changed)
    Q_PROPERTY(int count READ count NOTIFY changed)
    Q_PROPERTY(int readyCount READ readyCount NOTIFY changed)
    Q_PROPERTY(int pendingCount READ pendingCount NOTIFY changed)
    Q_PROPERTY(bool busy READ busy NOTIFY stateChanged)
    Q_PROPERTY(QString error READ error NOTIFY stateChanged)

public:
    static BatchAddVm &I();

    QVariantList items() const { return rows_; }
    int count() const { return int(entries_.size()); }
    int readyCount() const;
    int pendingCount() const;
    bool busy() const { return busy_; }
    QString error() const { return error_; }

    // 纯函数：从文本里解析 JM 号（去重、保持首次出现顺序、截断到 maxCount）。
    // 接受 `jm123` / `JM123` / `Jm123` 与纯数字 token；分隔符为换行 / 逗号 / 空白。
    static QStringList ParseIds(const QString &text, int maxCount = 1000);
    // 纯函数：按 mode（0..3）导出文本；越界 mode 按 0 处理。
    static QString FormatExport(const QVariantList &items, int mode);

    // 导入并立刻开始取作品信息；返回真正新增的条数（重复 id 不再追加）
    Q_INVOKABLE int addFromText(const QString &text);
    Q_INVOKABLE void removeAt(int index);
    Q_INVOKABLE void clear();
    // 把所有「可下载」的作品整本入队；返回入队的作品数
    Q_INVOKABLE int enqueueAll();
    Q_INVOKABLE QString exportText(int mode) const;

signals:
    void changed();
    void stateChanged();
    void toast(QString text, QString tone);

private:
    struct Entry {
        QString id;
        QString title;
        QStringList chapterIds;
        QStringList chapterNames;
        QString coverUrl;
        int state = 0;
        QString error;
    };

    BatchAddVm();
    void Wire();
    void Rebuild();
    void FetchInfo(int index);

    QVector<Entry> entries_;
    QVariantList rows_;
    bool busy_ = false;
    QString error_;
};
