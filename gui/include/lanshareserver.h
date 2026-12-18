// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL
#ifndef CHIAKI_LAN_SHARE_SERVER_H
#define CHIAKI_LAN_SHARE_SERVER_H

#include <QObject>
#include <lanvideoadaptive.h>
#include <QMutex>
#include <QJsonObject>
#include <QByteArray>
#include <QElapsedTimer>
#include <QString>
#include <QHash>
#include <QTcpServer>
#include <QTimer>
#include <memory>
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0) && !defined(QT_NO_SSL)
#include <QSslServer>
#endif
#include <chiaki/controller.h>
#include <chiaki/common.h>
#include <rtc/rtc.h>
#include <atomic>
#include <deque>

class LanAudioEncoder;
class LanMp4Video;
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
	void PublishVideoSample(const uint8_t *data, size_t size, ChiakiCodec sourceCodec, int framesLost);
	void SetAudioFormat(unsigned int channels, unsigned int rate);
	void PublishAudioPcm(const int16_t *pcm, size_t frames);
	void SendAppMessage(const QJsonObject &message, int ws = -1);
	bool HasControl(int ws);

signals:
	void VideoKeyframeRequested();
	void AppCommandRequested(int ws, const QJsonObject &command);
	void ControllerInput(quint32 buttons, int leftX, int leftY, int rightX, int rightY, int l2, int r2);

private:
	struct Playback
	{
		int height = 0, fps = 0, audioQuality = 0, videoQuality = 0; // 0 means Auto.
	};
	struct InputState
	{
		quint32 buttons = 0;
		int lx = 0, ly = 0, rx = 0, ry = 0, l2 = 0, r2 = 0;
		qint64 receivedMs = 0;
	};
	struct Viewer
	{
		QString name;
		int pc = -1;
		int track = -1;
		int audioTrack = -1;
		int channel = -1;
		bool vp8 = false;
		QByteArray passthroughFormat;
		bool passthroughBlocked = false;
		bool mp4 = false;
		quint64 offerGeneration = 0;
		bool waitingForSource = false;
		bool needsKeyframe = true;
		qint64 lastInputMs = 0;
		quint32 lastSequence = 0;
		bool hasSequence = false, inputActive = false;
		QByteArray lastState;
		qint64 tokenTime = 0;
		int inputTokens = 16;
		Playback playback;
		int profile = -1, audioQuality = 1, desired = 1, autoLevel = 1;
		uint32_t audioTimestamp = 0;
		bool hasAudioTimestamp = false;
		int good = 0, bad = 0;
		qint64 changedMs = 0;
		double minRtt = 0;
		bool audioEnabled = true;
		int lastEncoder = -1;
		qint64 reportMs = 0;
		qint64 statsMs = 0;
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
	void PublishAdaptive(const LanVideoAdaptive::Packet &packet);
	void CheckInputTimeout();
	void OnVideoEncoderFailed(bool vp8);
	void PublishEncodedAudio(int quality, const uint8_t *data, size_t size, uint32_t timestamp);
	static bool ValidPlayback(const Playback &playback);
	static int ResolveVideoProfile(const Playback &playback, int autoLevel);
	void ReadPlaybackLocked(Viewer &viewer, const QJsonObject &message);
	void SendPlaybackLocked(int ws, const Viewer &viewer);
	void UpdateQualityLocked();
	void HandleQualityLocked(int ws, const QJsonObject &message);
	void RequestVideoKeyframe();
	void CreateViewerPeer(int ws, const QString &sdp, bool passthrough, bool mp4, bool waitForSource = true);
	void PublishMp4Locked(const uint8_t *data, size_t size, uint32_t timestamp, bool idr, bool reset);
	void PublishPassthrough(const uint8_t *data, size_t size, uint32_t timestamp,
		const LanVideoAdaptive::SampleInfo &info, bool framesLost);
	int ViewerForPeerLocked(int pc) const;
	int ViewerForTrackLocked(int track) const;
	int ViewerForChannelLocked(int channel) const;
	void SendSignalLocked(int ws, const QJsonObject &message);
	void BroadcastControlStateLocked();
	void ReleaseControlLocked();
	void QueueControllerInputLocked(InputState input);
	void ClearControllerInputLocked();
	void DeliverControllerInput();

	QTcpServer httpServer;
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0) && !defined(QT_NO_SSL)
	QSslServer httpsServer;
#endif
	std::unique_ptr<LanVideoAdaptive> adaptive;
	std::array<std::unique_ptr<LanAudioEncoder>, 3> audioEncoders;
	unsigned int audioChannels = 0, audioRate = 0;
	QTimer inputTimer;
	qint64 lastIdrMs = -1000;
	qint64 layerRefresh[2 * LanVideoAdaptive::Profiles]{};
	QString url, shareAddress;
	ChiakiCodec codec;
	int webSocketServer = -1;
	QHash<int, Viewer> viewers;
	int controllerWebSocket = -1;
	bool sessionActive = false;
	QMutex rtcMutex;
	QElapsedTimer videoClock;
	QTimer keyframeTimer;
	LanVideoAdaptive::LayerMask activeLayers;
	QByteArray sourceSps, sourcePps, sourceH264Profile;
	std::unique_ptr<LanMp4Video> mp4Video;
	qint64 controlGeneration = 0;
	std::deque<InputState> pendingInput;
	bool inputDeliveryScheduled = false;
	std::atomic<quint64> consoleFramesLost{0};
	static std::atomic<LanShareServer *> instance;
};
#endif
