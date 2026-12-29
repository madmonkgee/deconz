#ifndef CONN_MONITOR_WIDGET_H
#define CONN_MONITOR_WIDGET_H

#include <QWidget>

class QCheckBox;
class QLabel;
class QPushButton;
class QSpinBox;
class QTimer;
class ConnMonitorPlugin;

class ConnMonitorWidget : public QWidget
{
    Q_OBJECT

public:
    explicit ConnMonitorWidget(ConnMonitorPlugin *plugin, QWidget *parent = nullptr);
    ~ConnMonitorWidget() override;

    void setPlugin(ConnMonitorPlugin *plugin);
    void onPluginUnloaded();
    void onPluginReloaded(ConnMonitorPlugin *plugin);

public Q_SLOTS:
    void startClicked();
    void stopClicked();
    void stopAfterToggled(bool checked);
    void refresh();

private:
    ConnMonitorPlugin *m_plugin = nullptr;
    QLabel *m_status = nullptr;
    QLabel *m_dbPath = nullptr;
    QLabel *m_eventCount = nullptr;
    QPushButton *m_start = nullptr;
    QPushButton *m_stop = nullptr;
    QCheckBox *m_stopAfter = nullptr;
    QSpinBox *m_durationMinutes = nullptr;
    QTimer *m_refreshTimer = nullptr;
};

#endif // CONN_MONITOR_WIDGET_H
