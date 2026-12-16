// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#ifndef CHIAKI_LAN_SHARE_SERVER_H
#define CHIAKI_LAN_SHARE_SERVER_H

#include <QObject>
#include <QMutex>
#include <QJsonObject>
#include <QByteArray>
#include <QElapsedTimer>
#include <QString>
#include <QHash>
#include <QTcpServer>
#include <QTimer>
#include <chiaki/controller.h>
#include <chiaki/common.h>
#include <rtc/rtc.h>
#include <atomic>

class LanShareServer : public QObject
{
	Q_OBJECT
public:
	explicit LanShareServer(ChiakiCodec codec, QObject *parent = nullptr);
	~LanShareServer() override;
	bool Start(QString *error = nullptr);
	void Stop();
	static LanShareServer *Instance() { return instance.load(); }
	void SetSessionActive(bool active, ChiakiCodec streamCodec = CHIAKI_CODEC_H264);
	QString Url() const { return url; }
	void PublishVideoSample(const uint8_t *data, size_t size);
	void SendAppMessage(const QJsonObject &message, int ws = -1);
	bool HasControl(int ws);

signals:
	void VideoKeyframeRequested();
	void AppCommandRequested(int ws, const QJsonObject &command);
	void ControllerInput(quint32 buttons, int leftX, int leftY, int rightX, int rightY, int l2, int r2);

private:
	struct Viewer
	{
		int pc = -1;
		int track = -1;
		int channel = -1;
		bool needsKeyframe = true;
		qint64 lastInputMs = 0;
	};
	static void WebSocketClient(int server, int ws, void *ptr);
	static void WebSocketMessage(int ws, const char *message, int size, void *ptr);
	static void WebSocketClosed(int ws, void *ptr);
	static void DataChannelClosed(int dc, void *ptr);
	static void GatheringStateChanged(int pc, rtcGatheringState state, void *ptr);
	static void DataChannelOpened(int pc, int dc, void *ptr);
	static void DataChannelMessage(int dc, const char *message, int size, void *ptr);
	static void PeerStateChanged(int pc, rtcState state, void *ptr);
	static void VideoPli(int track, void *ptr);
	void OnWebSocketClient(int ws);
	void OnWebSocketMessage(int ws, const QByteArray &message);
	void OnWebSocketClosed(int ws);
	void OnDataChannelClosed(int dc);
	void OnGatheringStateChanged(int pc, rtcGatheringState state);
	void OnDataChannelOpened(int pc, int dc);
	void OnDataChannelMessage(int dc, const char *message, int size);
	void OnPeerStateChanged(int pc, rtcState state);
	void ApplySessionActive(bool active, ChiakiCodec streamCodec);
	void RequestVideoKeyframe();
	void CreateViewerPeer(int ws, const QString &sdp);
	int ViewerForPeerLocked(int pc) const;
	int ViewerForTrackLocked(int track) const;
	int ViewerForChannelLocked(int channel) const;
	void SendSignalLocked(int ws, const QJsonObject &message);
	void BroadcastControlStateLocked();
	void ReleaseControlLocked();

	QTcpServer httpServer;
	QString url, shareAddress;
	ChiakiCodec codec;
	QByteArray videoVps, videoSps, videoPps;
	int webSocketServer = -1;
	QHash<int, Viewer> viewers;
	int controllerWebSocket = -1;
	bool sessionActive = false;
	QMutex rtcMutex;
	QElapsedTimer videoClock;
	QTimer keyframeTimer;
	qint64 lastKeyframeRequestMs = 0;
	qint64 controlGeneration = 0;
	static std::atomic<LanShareServer *> instance;
};
#endif
