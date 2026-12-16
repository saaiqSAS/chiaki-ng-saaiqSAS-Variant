// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include <lanshareserver.h>

#include <QByteArray>
#include <QDateTime>
#include <QFile>
#include <QHostAddress>
#include <QHash>
#include <QJsonDocument>
#include <QJsonObject>
#include <QList>
#include <QNetworkInterface>
#include <QRandomGenerator>
#include <QResource>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QTimer>
#include <QDebug>

#include <algorithm>
#include <limits>

static constexpr quint16 LAN_SHARE_HTTP_PORT = 80;
static constexpr quint16 LAN_SHARE_FALLBACK_HTTP_PORT = 8080;

struct BrowserVideoOffer
{
	QByteArray mid;
	QByteArray profile;
	int payloadType = -1;
};

static BrowserVideoOffer ParseBrowserVideoOffer(const QString &sdp, ChiakiCodec codec, const QByteArray &profilePrefix)
{
	BrowserVideoOffer result;
	QList<int> payloads;
	QHash<int, QByteArray> profiles;
	bool inVideo = false;
	const QByteArray wanted = codec == CHIAKI_CODEC_H264 ? "H264/90000" : "H265/90000";
	for(const QByteArray &rawLine : sdp.toUtf8().split('\n'))
	{
		const QByteArray line = rawLine.trimmed();
		if(line.startsWith("m="))
		{
			if(inVideo)
				break;
			inVideo = line.startsWith("m=video ");
			continue;
		}
		if(!inVideo)
			continue;
		if(line.startsWith("a=mid:"))
			result.mid = line.mid(6);
		else if(line.startsWith("a=rtpmap:"))
		{
			const int space = line.indexOf(' ', 9);
			bool ok = false;
			const int pt = space > 9 ? line.mid(9, space - 9).toInt(&ok) : -1;
			if(ok && pt >= 0 && pt <= 127 && line.mid(space + 1).toUpper() == wanted)
				payloads.append(pt);
		}
		else if(line.startsWith("a=fmtp:"))
		{
			const int space = line.indexOf(' ', 7);
			bool ok = false;
			const int pt = space > 7 ? line.mid(7, space - 7).toInt(&ok) : -1;
			if(ok)
				profiles.insert(pt, line.mid(space + 1));
		}
	}
	if(result.mid.isEmpty() || result.mid.size() > 64)
		return {};
	int bestScore = -1;
	for(int pt : payloads)
	{
		const QByteArray profile = profiles.value(pt);
		if(codec == CHIAKI_CODEC_H264 && !profile.contains("packetization-mode=1"))
			continue;
		const QByteArray lower = profile.toLower();
		int score = 0;
		if(profilePrefix.size() == 4 && lower.contains("profile-level-id=" + profilePrefix))
			score = 2;
		else if(profilePrefix.size() == 4 && lower.contains("profile-level-id=" + profilePrefix.left(2)))
			score = 1;
		if(score > bestScore)
		{
			bestScore = score;
			result.payloadType = pt;
			result.profile = profile;
		}
	}
	return result;
}

std::atomic<LanShareServer *> LanShareServer::instance{nullptr};

LanShareServer::LanShareServer(ChiakiCodec streamCodec, QObject *parent)
	: QObject(parent), codec(streamCodec)
{
	keyframeTimer.setInterval(1000);
	connect(&keyframeTimer, &QTimer::timeout, this, &LanShareServer::RequestVideoKeyframe);

	connect(&httpServer, &QTcpServer::newConnection, this, [this]() {
		while(QTcpSocket *socket = httpServer.nextPendingConnection())
		{
			socket->setReadBufferSize(64 * 1024);
			connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
			connect(socket, &QTcpSocket::readyRead, socket, [this, socket]() {
				const QByteArray header = socket->peek(16385);
				if(!header.contains("\r\n\r\n"))
				{
					if(header.size() >= 16385) socket->abort();
					return;
				}
				disconnect(socket, &QTcpSocket::readyRead, socket, nullptr);
				const QByteArray request = socket->readAll();
				const QByteArray firstLine = request.left(request.indexOf("\r\n"));

				// Forward WebSocket upgrades to the loopback RTC server so HTTP and
				// signaling use the same public TCP port.
				if(firstLine.startsWith("GET /ws HTTP/") && webSocketServer >= 0)
				{
					auto *upstream = new QTcpSocket(socket);
					connect(upstream, &QTcpSocket::connected, socket, [socket, upstream, request]() {
						upstream->write(request);
						upstream->write(socket->readAll());
						connect(socket, &QTcpSocket::readyRead, upstream, [socket, upstream]() {
							upstream->write(socket->readAll());
						});
					});
					connect(upstream, &QTcpSocket::readyRead, socket, [socket, upstream]() {
						socket->write(upstream->readAll());
					});
					connect(upstream, &QTcpSocket::disconnected, socket, [socket]() { socket->disconnectFromHost(); });
					connect(upstream, &QTcpSocket::errorOccurred, socket, [socket](QAbstractSocket::SocketError) { socket->abort(); });
					upstream->connectToHost(QHostAddress::LocalHost, rtcGetWebSocketServerPort(webSocketServer));
					return;
				}

				if(!firstLine.startsWith("GET / HTTP/"))
				{
					socket->write("HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
					socket->disconnectFromHost();
					return;
				}

				QFile pageFile(":/lan_share/viewer.html");
				if(!pageFile.open(QIODevice::ReadOnly))
				{
					socket->write("HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
					socket->disconnectFromHost();
					return;
				}
				QByteArray page = pageFile.readAll();
				page.replace("__VIDEO_CODEC__", codec == CHIAKI_CODEC_H264 ? "H264" : "H265");
				QByteArray response = "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: ";
				response += QByteArray::number(page.size()) + "\r\n\r\n" + page;
				socket->write(response);
				socket->disconnectFromHost();
			});
		}
	});
}

LanShareServer::~LanShareServer()
{
	Stop();
}

bool LanShareServer::Start(QString *error)
{
	if(webSocketServer >= 0 || httpServer.isListening())
		return true;

	if(instance.load() && instance.load() != this)
	{
		if(error)
			*error = tr("Another LAN sharing server is already running");
		return false;
	}
	instance.store(this);
	videoClock.start();
	// Ask the OS which interface carries the default IPv4 route. UDP connect
	// selects a route without sending a packet.
	shareAddress.clear();
	{
		QUdpSocket routeSocket;
		routeSocket.connectToHost(QHostAddress(QStringLiteral("192.0.2.1")), 9);
		if(routeSocket.state() == QAbstractSocket::ConnectedState || routeSocket.waitForConnected(1000))
		{
			const QHostAddress address = routeSocket.localAddress();
			if(address.protocol() == QAbstractSocket::IPv4Protocol && !address.isLoopback())
				shareAddress = address.toString();
		}
	}
	if(shareAddress.isEmpty())
	{
		QString fallback;
		for(const QNetworkInterface &interface : QNetworkInterface::allInterfaces())
		{
			if(!(interface.flags() & QNetworkInterface::IsUp) || (interface.flags() & QNetworkInterface::IsLoopBack))
				continue;
			for(const QNetworkAddressEntry &entry : interface.addressEntries())
			{
				if(entry.ip().protocol() != QAbstractSocket::IPv4Protocol)
					continue;
				if(fallback.isEmpty()) fallback = entry.ip().toString();
				const QString name = (interface.name() + QStringLiteral(" ") + interface.humanReadableName()).toLower();
				if(!name.contains(QStringLiteral("tailscale")) && !name.contains(QStringLiteral("virtual")) &&
				   !name.contains(QStringLiteral("vmware")) && !name.contains(QStringLiteral("vethernet")))
				{
					shareAddress = entry.ip().toString();
					break;
				}
			}
			if(!shareAddress.isEmpty()) break;
		}
		if(shareAddress.isEmpty()) shareAddress = fallback;
	}
	if(shareAddress.isEmpty()) shareAddress = QStringLiteral("127.0.0.1");

	if(!httpServer.listen(QHostAddress::AnyIPv4, LAN_SHARE_HTTP_PORT)
	   && !httpServer.listen(QHostAddress::AnyIPv4, LAN_SHARE_FALLBACK_HTTP_PORT))
	{
		if(error)
			*error = httpServer.errorString();
		Stop();
		return false;
	}

	rtcWsServerConfiguration wsConfig = {};
	wsConfig.port = 0;
	wsConfig.bindAddress = "127.0.0.1";
	wsConfig.maxMessageSize = 64 * 1024;
	webSocketServer = rtcCreateWebSocketServer(&wsConfig, WebSocketClient);
	if(webSocketServer < 0)
	{
		if(error)
			*error = tr("Could not start the WebRTC signaling server (%1)").arg(webSocketServer);
		Stop();
		return false;
	}

	url = httpServer.serverPort() == 80
		? QStringLiteral("http://%1").arg(shareAddress)
		: QStringLiteral("http://%1:%2").arg(shareAddress).arg(httpServer.serverPort());
	return true;
}

// Close RTC objects outside callbacks, after their entries have been removed.
static void DisposeLanObjects(int ws, int pc)
{
	if(pc >= 0) { rtcClosePeerConnection(pc); rtcDeletePeerConnection(pc); }
	if(ws >= 0) { rtcClose(ws); rtcDelete(ws); }
}

void LanShareServer::Stop()
{
	QList<int> sockets, peers;
	int wsServer = -1;
	{
		QMutexLocker locker(&rtcMutex);
		if(instance.load() == this) instance.store(nullptr);
		httpServer.close();
		wsServer = webSocketServer;
		webSocketServer = -1;
		for(auto it = viewers.cbegin(); it != viewers.cend(); ++it)
		{
			sockets.append(it.key());
			if(it->pc >= 0) peers.append(it->pc);
		}
		viewers.clear();
		ReleaseControlLocked();
		sessionActive = false;
	}
	keyframeTimer.stop();
	for(int pc : peers) DisposeLanObjects(-1, pc);
	for(int ws : sockets) DisposeLanObjects(ws, -1);
	if(wsServer >= 0) rtcDeleteWebSocketServer(wsServer);
	url.clear();
}

void LanShareServer::ReleaseControlLocked()
{
	if(controllerWebSocket < 0) return;
	controllerWebSocket = -1;
	++controlGeneration;
	emit ControllerInput(0, 0, 0, 0, 0, 0, 0);
}

void LanShareServer::SendSignalLocked(int ws, const QJsonObject &message)
{
	const auto it = viewers.constFind(ws);
	if(it == viewers.cend() || !rtcIsOpen(ws)) return;
	const QByteArray data = QJsonDocument(message).toJson(QJsonDocument::Compact);
	rtcSendMessage(ws, data.constData(), -1);
}

void LanShareServer::BroadcastControlStateLocked()
{
	const int count = viewers.size();
	for(auto it = viewers.cbegin(); it != viewers.cend(); ++it)
	{
		SendSignalLocked(it.key(), QJsonObject{
			{QStringLiteral("type"), QStringLiteral("control_state")},
			{QStringLiteral("hasControl"), controllerWebSocket == it.key()},
			{QStringLiteral("hasOwner"), controllerWebSocket >= 0},
			{QStringLiteral("generation"), controllerWebSocket == it.key() ? controlGeneration : 0},
			{QStringLiteral("viewers"), count}});
	}
}

bool LanShareServer::HasControl(int ws)
{
	QMutexLocker locker(&rtcMutex);
	const auto it = viewers.constFind(ws);
	return ws >= 0 && ws == controllerWebSocket && it != viewers.cend();
}

void LanShareServer::SendAppMessage(const QJsonObject &message, int ws)
{
	QMutexLocker locker(&rtcMutex);
	if(ws >= 0) SendSignalLocked(ws, message);
	else for(auto it = viewers.cbegin(); it != viewers.cend(); ++it) SendSignalLocked(it.key(), message);
}

void LanShareServer::SetSessionActive(bool active, ChiakiCodec streamCodec)
{
	// Serialize peer lifecycle and timer changes with browser signaling.
	QMetaObject::invokeMethod(this, [this, active, streamCodec] {
		ApplySessionActive(active, streamCodec);
	}, Qt::QueuedConnection);
}

void LanShareServer::ApplySessionActive(bool active, ChiakiCodec streamCodec)
{
	QList<int> peers;
	{
		QMutexLocker locker(&rtcMutex);
		if(sessionActive == active && codec == streamCodec) return;
		if(codec != streamCodec || !active)
		{
			videoVps.clear(); videoSps.clear(); videoPps.clear();
		}
		codec = streamCodec;
		sessionActive = active;
		for(auto it = viewers.begin(); it != viewers.end(); ++it)
		{
			if(!active && it->pc >= 0)
			{
				peers.append(it->pc);
				it->pc = it->track = it->channel = -1;
			}
			it->needsKeyframe = true;
			SendSignalLocked(it.key(), QJsonObject{
					{QStringLiteral("type"), active ? QStringLiteral("ready") : QStringLiteral("status")},
					{QStringLiteral("message"), active ? QStringLiteral("Console connected") : QStringLiteral("No console session connected")}});
		}
		if(!active && controllerWebSocket >= 0)
			emit ControllerInput(0, 0, 0, 0, 0, 0, 0);
	}
	if(!active) keyframeTimer.stop();
	for(int pc : peers) DisposeLanObjects(-1, pc);
}

static size_t FindNalStart(const uint8_t *data, size_t size, size_t from, size_t *prefix)
{
	for(size_t i = from; i + 2 < size; ++i)
	{
		if(data[i] || data[i + 1]) continue;
		if(data[i + 2] == 1) { *prefix = 3; return i; }
		if(i + 3 < size && data[i + 2] == 0 && data[i + 3] == 1) { *prefix = 4; return i; }
	}
	*prefix = 0;
	return size;
}

void LanShareServer::PublishVideoSample(const uint8_t *data, size_t size)
{
	if(!data || !size || size > static_cast<size_t>(std::numeric_limits<int>::max())) return;
	QMutexLocker locker(&rtcMutex);
	bool keyframe = false;
	size_t prefix = 0;
	size_t start = FindNalStart(data, size, 0, &prefix);
	while(start < size)
	{
		const size_t payload = start + prefix;
		size_t nextPrefix = 0;
		const size_t next = FindNalStart(data, size, payload + 1, &nextPrefix);
		if(payload < next)
		{
			const unsigned type = codec == CHIAKI_CODEC_H264 ? data[payload] & 31 : (data[payload] >> 1) & 63;
			QByteArray *parameter = nullptr;
			if(codec == CHIAKI_CODEC_H264)
			{
				if(type == 7) parameter = &videoSps;
				if(type == 8) parameter = &videoPps;
				if(type == 5) keyframe = true;
			}
			else
			{
				if(type == 32) parameter = &videoVps;
				if(type == 33) parameter = &videoSps;
				if(type == 34) parameter = &videoPps;
				if(type >= 19 && type <= 21) keyframe = true;
			}
			if(parameter)
			{
				QByteArray nal("\0\0\0\1", 4);
				nal.append(reinterpret_cast<const char *>(data + payload), static_cast<int>(next - payload));
				*parameter = nal;
			}
		}
		start = next; prefix = nextPrefix;
	}

	QByteArray accessUnit;
	for(auto it = viewers.begin(); it != viewers.end(); ++it)
	{
		if(it->track < 0 || !rtcIsOpen(it->track)) continue;
		if(it->needsKeyframe && (!keyframe || videoSps.isEmpty() || videoPps.isEmpty())) continue;
		uint32_t timestamp = 0;
		if(rtcTransformSecondsToTimestamp(it->track, static_cast<double>(videoClock.nsecsElapsed()) / 1000000000.0, &timestamp) == RTC_ERR_SUCCESS)
			rtcSetTrackRtpTimestamp(it->track, timestamp);
		if(it->needsKeyframe)
		{
			if(accessUnit.isEmpty())
			{
				accessUnit = videoVps + videoSps + videoPps;
				accessUnit.append(reinterpret_cast<const char *>(data), static_cast<int>(size));
			}
			if(rtcSendMessage(it->track, accessUnit.constData(), accessUnit.size()) == RTC_ERR_SUCCESS)
				it->needsKeyframe = false;
		}
		else rtcSendMessage(it->track, reinterpret_cast<const char *>(data), static_cast<int>(size));
	}
}

int LanShareServer::ViewerForPeerLocked(int pc) const
{
	if(pc < 0) return -1;
	for(auto it = viewers.cbegin(); it != viewers.cend(); ++it) if(it->pc == pc) return it.key();
	return -1;
}
int LanShareServer::ViewerForTrackLocked(int track) const
{
	if(track < 0) return -1;
	for(auto it = viewers.cbegin(); it != viewers.cend(); ++it) if(it->track == track) return it.key();
	return -1;
}
int LanShareServer::ViewerForChannelLocked(int channel) const
{
	if(channel < 0) return -1;
	for(auto it = viewers.cbegin(); it != viewers.cend(); ++it) if(it->channel == channel) return it.key();
	return -1;
}

void LanShareServer::WebSocketClient(int, int ws, void *)
{
	if(auto *server = instance.load()) server->OnWebSocketClient(ws);
}
void LanShareServer::WebSocketMessage(int ws, const char *message, int size, void *ptr)
{
	auto *self = static_cast<LanShareServer *>(ptr);
	if(!self || !message || size < -(64 * 1024 + 1) || size > 64 * 1024) return;
	if(size < 0) size = -size - 1;
	const QByteArray copy(message, size);
	QMetaObject::invokeMethod(self, [self, ws, copy] { self->OnWebSocketMessage(ws, copy); }, Qt::QueuedConnection);
}
void LanShareServer::WebSocketClosed(int ws, void *ptr)
{
	if(auto *self = static_cast<LanShareServer *>(ptr))
		QMetaObject::invokeMethod(self, [self, ws] { self->OnWebSocketClosed(ws); }, Qt::QueuedConnection);
}
void LanShareServer::DataChannelClosed(int dc, void *ptr)
{
	if(auto *self = static_cast<LanShareServer *>(ptr)) self->OnDataChannelClosed(dc);
}
void LanShareServer::GatheringStateChanged(int pc, rtcGatheringState state, void *ptr)
{
	if(auto *self = static_cast<LanShareServer *>(ptr))
		QMetaObject::invokeMethod(self, [self, pc, state] { self->OnGatheringStateChanged(pc, state); }, Qt::QueuedConnection);
}
void LanShareServer::DataChannelOpened(int pc, int dc, void *ptr)
{
	if(auto *self = static_cast<LanShareServer *>(ptr)) self->OnDataChannelOpened(pc, dc);
}
void LanShareServer::DataChannelMessage(int dc, const char *message, int size, void *ptr)
{
	if(auto *self = static_cast<LanShareServer *>(ptr)) self->OnDataChannelMessage(dc, message, size);
}
void LanShareServer::PeerStateChanged(int pc, rtcState state, void *ptr)
{
	if(auto *self = static_cast<LanShareServer *>(ptr))
		QMetaObject::invokeMethod(self, [self, pc, state] { self->OnPeerStateChanged(pc, state); }, Qt::QueuedConnection);
}
void LanShareServer::VideoPli(int track, void *ptr)
{
	auto *self = static_cast<LanShareServer *>(ptr);
	if(!self) return;
	{
		QMutexLocker locker(&self->rtcMutex);
		const int ws = self->ViewerForTrackLocked(track);
		if(ws < 0) return;
		self->viewers[ws].needsKeyframe = true;
	}
	QMetaObject::invokeMethod(self, [self] { self->RequestVideoKeyframe(); }, Qt::QueuedConnection);
}

void LanShareServer::OnWebSocketClient(int ws)
{
	QMutexLocker locker(&rtcMutex);
	viewers.insert(ws, Viewer{});
	rtcSetUserPointer(ws, this);
	rtcSetMessageCallback(ws, WebSocketMessage);
	rtcSetClosedCallback(ws, WebSocketClosed);
}

void LanShareServer::OnWebSocketMessage(int ws, const QByteArray &message)
{
	const QJsonDocument document = QJsonDocument::fromJson(message);
	if(!document.isObject()) return;
	const QJsonObject object = document.object();
	const QString type = object.value(QStringLiteral("type")).toString();
	QMutexLocker locker(&rtcMutex);
	auto it = viewers.find(ws);
	if(it == viewers.end()) return;
	if(type == QStringLiteral("hello"))
	{
		SendSignalLocked(ws, QJsonObject{
			{QStringLiteral("type"), sessionActive ? QStringLiteral("ready") : QStringLiteral("status")},
			{QStringLiteral("message"), sessionActive ? QStringLiteral("Connected") : QStringLiteral("No console session connected")}});
		BroadcastControlStateLocked();
		return;
	}
	if(type == QStringLiteral("take_control"))
	{
		if(controllerWebSocket != ws)
		{
			ReleaseControlLocked();
			controllerWebSocket = ws;
			++controlGeneration;
			it->lastInputMs = 0;
			BroadcastControlStateLocked();
		}
		return;
	}
	if(type == QStringLiteral("release_control"))
	{
		if(controllerWebSocket == ws) { ReleaseControlLocked(); BroadcastControlStateLocked(); }
		return;
	}
	if(type == QStringLiteral("app_list") || type == QStringLiteral("app_connect") || type == QStringLiteral("app_disconnect"))
	{
		if(type != QStringLiteral("app_list") && controllerWebSocket != ws)
		{
			SendSignalLocked(ws, QJsonObject{{QStringLiteral("type"), QStringLiteral("app_result")},
				{QStringLiteral("message"), QStringLiteral("Get control first")}});
			return;
		}
		locker.unlock();
		emit AppCommandRequested(ws, object);
		return;
	}
	if(type == QStringLiteral("restart_stream") && sessionActive)
	{
		const int pc = it->pc;
		it->pc = it->track = it->channel = -1;
		it->needsKeyframe = true;
		if(controllerWebSocket == ws) emit ControllerInput(0, 0, 0, 0, 0, 0, 0);
		SendSignalLocked(ws, QJsonObject{{QStringLiteral("type"), QStringLiteral("ready")}});
		locker.unlock();
		DisposeLanObjects(-1, pc);
		return;
	}
	if(type != QStringLiteral("offer") || !sessionActive || it->pc >= 0) return;
	const QString sdp = object.value(QStringLiteral("sdp")).toString();
	locker.unlock();
	CreateViewerPeer(ws, sdp);
}

void LanShareServer::CreateViewerPeer(int ws, const QString &sdp)
{
	ChiakiCodec streamCodec;
	QByteArray profilePrefix;
	{
		QMutexLocker locker(&rtcMutex);
		auto it = viewers.find(ws);
		if(it == viewers.end() || !sessionActive || it->pc >= 0) return;
		streamCodec = codec;
		if(streamCodec == CHIAKI_CODEC_H264 && videoSps.size() >= 8)
			profilePrefix = videoSps.mid(5, 2).toHex();
	}
	auto fail = [this, ws](int pc, const QString &reason) {
		{
			QMutexLocker locker(&rtcMutex);
			auto it = viewers.find(ws);
			if(it != viewers.end() && it->pc == pc)
			{
				it->pc = it->track = it->channel = -1;
				it->needsKeyframe = true;
			}
			SendSignalLocked(ws, QJsonObject{{QStringLiteral("type"), QStringLiteral("stream_error")},
				{QStringLiteral("message"), reason}});
		}
		DisposeLanObjects(-1, pc);
	};
	const BrowserVideoOffer offer = ParseBrowserVideoOffer(sdp, streamCodec, profilePrefix);
	if(offer.payloadType < 0)
	{
		fail(-1, tr("Browser offer has no compatible video codec"));
		return;
	}
	rtcConfiguration config = {};
	const int pc = rtcCreatePeerConnection(&config);
	if(pc < 0) { fail(-1, tr("Could not create WebRTC peer")); return; }
	{
		QMutexLocker locker(&rtcMutex);
		auto it = viewers.find(ws);
		if(it == viewers.end() || !sessionActive || it->pc >= 0)
		{
			locker.unlock(); DisposeLanObjects(-1, pc); return;
		}
		it->pc = pc;
		it->needsKeyframe = true;
	}
	rtcSetUserPointer(pc, this);
	rtcSetGatheringStateChangeCallback(pc, GatheringStateChanged);
	rtcSetDataChannelCallback(pc, DataChannelOpened);
	rtcSetStateChangeCallback(pc, PeerStateChanged);

	rtcTrackInit trackInit = {};
	trackInit.direction = RTC_DIRECTION_SENDONLY;
	trackInit.codec = streamCodec == CHIAKI_CODEC_H264 ? RTC_CODEC_H264 : RTC_CODEC_H265;
	trackInit.payloadType = offer.payloadType;
	trackInit.ssrc = QRandomGenerator::global()->generate();
	trackInit.mid = offer.mid.constData();
	trackInit.profile = offer.profile.isEmpty() ? nullptr : offer.profile.constData();
	trackInit.name = "Chiaki Remote Play";
	trackInit.msid = "chiaki-lan";
	trackInit.trackId = "chiaki-video";
	const int track = rtcAddTrackEx(pc, &trackInit);
	if(track < 0) { fail(pc, tr("Could not create the Remote Play video track")); return; }
	{
		QMutexLocker locker(&rtcMutex);
		auto it = viewers.find(ws);
		if(it == viewers.end() || it->pc != pc)
		{
			locker.unlock(); DisposeLanObjects(-1, pc); return;
		}
		it->track = track;
	}
	rtcPacketizerInit packetizer = {};
	packetizer.ssrc = trackInit.ssrc;
	packetizer.cname = "chiaki-lan-share";
	packetizer.payloadType = offer.payloadType;
	packetizer.clockRate = 90000;
	packetizer.maxFragmentSize = 1200;
	packetizer.nalSeparator = RTC_NAL_SEPARATOR_START_SEQUENCE;
	if(streamCodec == CHIAKI_CODEC_H264) rtcSetH264Packetizer(track, &packetizer);
	else rtcSetH265Packetizer(track, &packetizer);
	rtcChainRtcpSrReporter(track);
	rtcChainRtcpNackResponder(track, 512);
	rtcSetUserPointer(track, this);
	rtcChainPliHandler(track, VideoPli);
	if(sdp.isEmpty() || rtcSetRemoteDescription(pc, sdp.toUtf8().constData(), "offer") != RTC_ERR_SUCCESS)
		fail(pc, tr("Could not accept the browser offer"));
}

void LanShareServer::OnWebSocketClosed(int ws)
{
	int pc = -1;
	{
		QMutexLocker locker(&rtcMutex);
		auto it = viewers.find(ws);
		if(it == viewers.end()) return;
		pc = it->pc;
		if(controllerWebSocket == ws) ReleaseControlLocked();
		viewers.erase(it);
		BroadcastControlStateLocked();
	}
	DisposeLanObjects(ws, pc);
}

void LanShareServer::OnGatheringStateChanged(int pc, rtcGatheringState state)
{
	if(state != RTC_GATHERING_COMPLETE) return;
	QMutexLocker locker(&rtcMutex);
	const int ws = ViewerForPeerLocked(pc);
	if(ws < 0) return;
	const int length = rtcGetLocalDescription(pc, nullptr, 0);
	if(length <= 1) return;
	QByteArray sdp(length, '\0');
	if(rtcGetLocalDescription(pc, sdp.data(), sdp.size()) < 0) return;
	const int typeLength = rtcGetLocalDescriptionType(pc, nullptr, 0);
	QByteArray type(std::max(32, typeLength), '\0');
	if(rtcGetLocalDescriptionType(pc, type.data(), type.size()) < 0) return;
	SendSignalLocked(ws, QJsonObject{{QStringLiteral("type"), QStringLiteral("answer")},
		{QStringLiteral("sdp"), QString::fromUtf8(sdp.constData())},
		{QStringLiteral("descriptionType"), QString::fromUtf8(type.constData())}});
}

void LanShareServer::OnDataChannelOpened(int pc, int dc)
{
	QMutexLocker locker(&rtcMutex);
	const int ws = ViewerForPeerLocked(pc);
	if(ws < 0) return;
	viewers[ws].channel = dc;
	rtcSetUserPointer(dc, this);
	rtcSetMessageCallback(dc, DataChannelMessage);
	rtcSetClosedCallback(dc, DataChannelClosed);
}

void LanShareServer::OnDataChannelClosed(int dc)
{
	QMutexLocker locker(&rtcMutex);
	const int ws = ViewerForChannelLocked(dc);
	if(ws < 0) return;
	viewers[ws].channel = -1;
	if(controllerWebSocket == ws) emit ControllerInput(0, 0, 0, 0, 0, 0, 0);
}

void LanShareServer::OnDataChannelMessage(int dc, const char *message, int size)
{
	if(!message || size < -513 || size > 512) return;
	if(size < 0) size = -size - 1;
	if(size == 0) return;
	const QJsonDocument document = QJsonDocument::fromJson(QByteArray(message, size));
	if(!document.isObject()) return;
	const QJsonObject input = document.object();
	if(input.value(QStringLiteral("type")).toString() != QStringLiteral("input")) return;
	QMutexLocker locker(&rtcMutex);
	const int ws = ViewerForChannelLocked(dc);
	if(ws < 0 || ws != controllerWebSocket || input.value(QStringLiteral("generation")).toVariant().toLongLong() != controlGeneration) return;
	const qint64 now = QDateTime::currentMSecsSinceEpoch();
	auto it = viewers.find(ws);
	if(now - it->lastInputMs < 8) return;
	it->lastInputMs = now;
	const auto bounded = [](int value) { return std::max(-32767, std::min(32767, value)); };
	emit ControllerInput(static_cast<quint32>(input.value(QStringLiteral("buttons")).toInt()) & 0xffffu,
		bounded(input.value(QStringLiteral("lx")).toInt()), bounded(input.value(QStringLiteral("ly")).toInt()),
		bounded(input.value(QStringLiteral("rx")).toInt()), bounded(input.value(QStringLiteral("ry")).toInt()),
		std::max(0, std::min(255, input.value(QStringLiteral("l2")).toInt())),
		std::max(0, std::min(255, input.value(QStringLiteral("r2")).toInt())));
}

void LanShareServer::RequestVideoKeyframe()
{
	bool waiting = false, ready = false, request = false;
	{
		QMutexLocker locker(&rtcMutex);
		for(const auto &viewer : viewers)
		{
			if(viewer.pc < 0 || !viewer.needsKeyframe) continue;
			waiting = true;
			if(viewer.track >= 0 && rtcIsOpen(viewer.track)) ready = true;
		}
		const qint64 now = QDateTime::currentMSecsSinceEpoch();
		if(ready && now - lastKeyframeRequestMs >= 1000)
		{
			lastKeyframeRequestMs = now;
			request = true;
		}
	}
	if(waiting && !keyframeTimer.isActive()) keyframeTimer.start();
	if(!waiting) keyframeTimer.stop();
	if(request) emit VideoKeyframeRequested();
}

void LanShareServer::OnPeerStateChanged(int pc, rtcState state)
{
	if(state == RTC_CONNECTED) { RequestVideoKeyframe(); return; }
	if(state != RTC_FAILED && state != RTC_CLOSED && state != RTC_DISCONNECTED) return;
	{
		QMutexLocker locker(&rtcMutex);
		const int ws = ViewerForPeerLocked(pc);
		if(ws < 0) return;
		auto &viewer = viewers[ws];
		viewer.pc = viewer.track = viewer.channel = -1;
		viewer.needsKeyframe = true;
		if(controllerWebSocket == ws) { ReleaseControlLocked(); BroadcastControlStateLocked(); }
		SendSignalLocked(ws, QJsonObject{{QStringLiteral("type"), QStringLiteral("stream_error")},
			{QStringLiteral("message"), QStringLiteral("Video connection lost")}});
	}
	DisposeLanObjects(-1, pc);
	RequestVideoKeyframe();
}
