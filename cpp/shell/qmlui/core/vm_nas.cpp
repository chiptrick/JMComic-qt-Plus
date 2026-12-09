#include "vm_nas.h"

#include <QDateTime>

#include "nas_store.h"

NasVm &NasVm::I()
{
    static NasVm vm;
    return vm;
}

NasVm::NasVm() { Rebuild(); }

QStringList NasVm::types() const
{
    return NasStore::Types();
}

void NasVm::Rebuild()
{
    nodes_.clear();
    const QVector<NasNode> all = NasStore::Load();
    for (const NasNode &n : all) {
        nodes_.append(QVariantMap{
            {QStringLiteral("id"), n.id},
            {QStringLiteral("name"), n.name},
            {QStringLiteral("type"), n.type},
            {QStringLiteral("typeLabel"), NasStore::TypeLabel(n.type)},
            {QStringLiteral("target"), n.target},
            {QStringLiteral("user"), n.user},
            {QStringLiteral("ok"), n.ok},
            {QStringLiteral("status"), n.status},
            {QStringLiteral("describe"), NasStore::DescribeProbe(n)},
        });
    }
    emit changed();
}

void NasVm::reload()
{
    Rebuild();
}

bool NasVm::add(const QString &name, const QString &type, const QString &target,
                const QString &user, const QString &pass)
{
    NasNode n;
    n.name = name.trimmed();
    n.type = type;
    n.target = target.trimmed();
    n.user = user;
    n.pass = pass;
    n.id = QStringLiteral("nas-%1-%2")
               .arg(QDateTime::currentMSecsSinceEpoch())
               .arg(nodes_.size() + 1);

    QString err;
    if (!NasStore::Validate(&n, &err)) {
        error_ = err;
        emit stateChanged();
        return false;
    }
    error_.clear();

    QVector<NasNode> all = NasStore::Load();
    all.append(n);
    if (!NasStore::Save(all, &err)) {
        error_ = err;
        emit stateChanged();
        return false;
    }
    Rebuild();
    emit toast(QStringLiteral("节点已添加"), QStringLiteral("success"));
    return true;
}

bool NasVm::remove(const QString &id)
{
    QVector<NasNode> all = NasStore::Load();
    for (int i = 0; i < all.size(); ++i) {
        if (all.at(i).id == id) {
            all.removeAt(i);
            QString err;
            if (!NasStore::Save(all, &err)) {
                error_ = err;
                emit stateChanged();
                return false;
            }
            Rebuild();
            return true;
        }
    }
    return false;
}

void NasVm::probe(const QString &id)
{
    QVector<NasNode> all = NasStore::Load();
    for (const NasNode &n : all) {
        if (n.id != id)
            continue;
        busy_ = true;
        emit stateChanged();
        NasStore::Probe(n, [this, id](const NasNode &result) {
            // 回调在主线程（NasStore::Probe 内部保证），这里直接写回状态
            QVector<NasNode> cur = NasStore::Load();
            for (int i = 0; i < cur.size(); ++i) {
                if (cur.at(i).id == id) {
                    cur[i].ok = result.ok;
                    cur[i].status = result.status;
                }
            }
            QString err;
            NasStore::Save(cur, &err);
            busy_ = false;
            Rebuild();
            emit stateChanged();
        });
        return;
    }
}
