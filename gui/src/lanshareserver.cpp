// SPDX-License-Identifier: LicenseRef-AGPL-3.0-only-OpenSSL

#include <lanshareserver.h>
#include <lanvideoadaptive.h>
#include <lanaudioencoder.h>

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
#include <QRegularExpression>
#include <QResource>
#include <QTcpSocket>
#include <QUdpSocket>
#include <QTimer>
#include <QDebug>
#include <QCoreApplication>
#include <QDir>
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0) && !defined(QT_NO_SSL)
#include <QSslCertificate>
#include <QSslConfiguration>
#include <QSslKey>
#include <QSslSocket>
#endif

#include <algorithm>
#include <limits>
#include <QtEndian>
#include <cstring>

static constexpr quint16 LAN_SHARE_HTTP_PORT = 80;
static constexpr quint16 LAN_SHARE_FALLBACK_HTTP_PORT = 8080;
static constexpr quint16 LAN_SHARE_HTTPS_PORT = 8443;
static constexpr int audioBitrates[] = {40000, 32000, 28000, 24000, 20000};

struct BrowserAudioOffer { QByteArray mid; int payloadType = -1; };
static BrowserAudioOffer ParseBrowserAudioOffer(const QString &sdp)
{
	BrowserAudioOffer result;
	bool inAudio = false;
	for(const QByteArray &rawLine : sdp.toUtf8().split('\n'))
	{
		const QByteArray line = rawLine.trimmed();
		if(line.startsWith("m="))
		{
			if(inAudio) break;
			inAudio = line.startsWith("m=audio ") && !line.startsWith("m=audio 0 ");
		}
		else if(inAudio && line.startsWith("a=mid:")) result.mid = line.mid(6);
		else if(inAudio && line.startsWith("a=rtpmap:"))
		{
			const int space = line.indexOf(' ', 9);
			bool ok = false;
			const int pt = space > 9 ? line.mid(9, space - 9).toInt(&ok) : -1;
			if(ok && pt >= 0 && pt <= 127 && line.mid(space + 1).toUpper() == "OPUS/48000/2")
				result.payloadType = pt;
		}
	}
	if(result.mid.isEmpty() || result.mid.size() > 64) return {};
	return result;
}

struct BrowserVideoOffer
{
	QByteArray mid;
	QByteArray profile;
	int payloadType = -1;
};

static BrowserVideoOffer ParseBrowserVideoOffer(const QString &sdp, const QByteArray &wanted, bool h264, const QByteArray &profilePrefix)
{
	BrowserVideoOffer result;
	QList<int> payloads;
	QHash<int, QByteArray> profiles;
	bool inVideo = false;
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
		if(h264 && !profile.contains("packetization-mode=1"))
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
	keyframeTimer.setInterval(350);
	inputTimer.setInterval(75);
	connect(&inputTimer, &QTimer::timeout, this, &LanShareServer::CheckInputTimeout);
	connect(&keyframeTimer, &QTimer::timeout, this, &LanShareServer::RequestVideoKeyframe);
	audioEncoder = std::make_unique<LanAudioEncoder>(
		[this](const uint8_t *data, size_t size, uint32_t timestamp) { PublishEncodedAudio(data, size, timestamp); });
	adaptive = std::make_unique<LanVideoAdaptive>(
		[this](const LanVideoAdaptive::Packet &packet) { PublishAdaptive(packet); },
		[this] { QMetaObject::invokeMethod(this, [this] {
			const auto now = videoClock.elapsed();
			if(now - lastIdrMs >= 500) { lastIdrMs = now; emit VideoKeyframeRequested(); }
		}, Qt::QueuedConnection); },
		[this](bool vp8) { QMetaObject::invokeMethod(this, [this, vp8] { OnVideoEncoderFailed(vp8); }, Qt::QueuedConnection); });

	auto acceptConnections = [this](QTcpServer *listener) {
		while(QTcpSocket *socket = listener->nextPendingConnection())
		{
			socket->setReadBufferSize(64 * 1024);
			connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
			auto processRequest = [this, socket]() {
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

				const bool inputScript = firstLine.startsWith("GET /input.js HTTP/");
				if(!firstLine.startsWith("GET / HTTP/") && !inputScript)
				{
					socket->write("HTTP/1.1 404 Not Found\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
					socket->disconnectFromHost();
					return;
				}

				QFile pageFile(inputScript ? ":/lan_share/input.js" : ":/lan_share/viewer.html");
				if(!pageFile.open(QIODevice::ReadOnly))
				{
					socket->write("HTTP/1.1 500 Internal Server Error\r\nConnection: close\r\nContent-Length: 0\r\n\r\n");
					socket->disconnectFromHost();
					return;
				}
				QByteArray page = pageFile.readAll();
				page.replace("__VIDEO_CODEC__", codec == CHIAKI_CODEC_H264 ? "H264" : "H265");
				QByteArray response = "HTTP/1.1 200 OK\r\nContent-Type: ";
				response += inputScript ? "application/javascript; charset=utf-8" : "text/html; charset=utf-8";
				response += "\r\nCache-Control: no-store\r\nConnection: close\r\nContent-Length: ";
				response += QByteArray::number(page.size()) + "\r\n\r\n" + page;
				socket->write(response);
				socket->disconnectFromHost();
			};
			connect(socket, &QTcpSocket::readyRead, socket, processRequest);
			if(socket->bytesAvailable() > 0) processRequest();
		}
	};
	connect(&httpServer, &QTcpServer::newConnection, this, [this, acceptConnections] { acceptConnections(&httpServer); });
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0) && !defined(QT_NO_SSL)
	connect(&httpsServer, &QTcpServer::pendingConnectionAvailable, this, [this, acceptConnections] { acceptConnections(&httpsServer); });
#endif
}

LanShareServer::~LanShareServer()
{
	audioEncoder.reset();
	adaptive.reset();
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
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0) && !defined(QT_NO_SSL)
	const QDir appDir(QCoreApplication::applicationDirPath());
	QFile certFile(appDir.filePath(QStringLiteral("lan-share-cert.pem")));
	QFile keyFile(appDir.filePath(QStringLiteral("lan-share-key.pem")));
	if(certFile.exists() || keyFile.exists())
	{
		if(certFile.open(QIODevice::ReadOnly) && keyFile.open(QIODevice::ReadOnly))
		{
			const QSslCertificate cert(certFile.readAll(), QSsl::Pem);
			const QSslKey key(keyFile.readAll(), QSsl::Rsa, QSsl::Pem, QSsl::PrivateKey);
			if(!cert.isNull() && !key.isNull())
			{
				QSslConfiguration config = QSslConfiguration::defaultConfiguration();
				config.setLocalCertificate(cert);
				config.setPrivateKey(key);
				config.setPeerVerifyMode(QSslSocket::VerifyNone);
				httpsServer.setSslConfiguration(config);
				if(httpsServer.listen(QHostAddress::AnyIPv4, LAN_SHARE_HTTPS_PORT))
					url = QStringLiteral("https://%1:%2").arg(shareAddress).arg(httpsServer.serverPort());
			}
		}
		if(!httpsServer.isListening()) qWarning() << "LAN HTTPS could not start; check certificate, key and port 8443";
	}
#endif
	return true;
}

// Close RTC objects outside callbacks, after their entries have been removed.
static void DisposeLanObjects(int ws, int pc)
{
	if(pc >= 0) { rtcClosePeerConnection(pc); rtcDeletePeerConnection(pc); }
	if(ws >= 0) { rtcClose(ws); rtcDelete(ws); }
}

void LanShareServer::OnVideoEncoderFailed(bool vp8)
{
	QList<int> peers;
	{
		QMutexLocker locker(&rtcMutex);
		if(!vp8) { videoVps.clear(); videoSps.clear(); videoPps.clear(); }
		for(auto it = viewers.begin(); it != viewers.end(); ++it)
		{
			if(it->pc < 0 || !it->transcoded || it->vp8 != vp8) continue;
			peers.append(it->pc);
			it->pc = it->track = it->audioTrack = it->channel = -1;
			it->needsKeyframe = true;
			if(controllerWebSocket == it.key()) ReleaseControlLocked();
			SendSignalLocked(it.key(), QJsonObject{{QStringLiteral("type"), QStringLiteral("stream_error")},
				{QStringLiteral("message"), vp8 ? tr("VP8 encoding failed") : tr("H.264 encoding failed")}});
		}
		UpdateQualityLocked();
		BroadcastControlStateLocked();
	}
	for(int pc : peers) DisposeLanObjects(-1, pc);
	RequestVideoKeyframe();
}

void LanShareServer::Stop()
{
	QList<int> sockets, peers;
	int wsServer = -1;
	{
		QMutexLocker locker(&rtcMutex);
		if(instance.load() == this) instance.store(nullptr);
		httpServer.close();
#if QT_VERSION >= QT_VERSION_CHECK(6, 4, 0) && !defined(QT_NO_SSL)
		httpsServer.close();
#endif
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
	if(adaptive) adaptive->Reset();
	activeLayers = 0;
	inputTimer.stop();
	if(audioEncoder) audioEncoder->Reset();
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
	inputTimer.stop();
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
	int count = 0;
	for(const auto &viewer : viewers) if(!viewer.name.isEmpty()) ++count;
	const QString ownerName = controllerWebSocket >= 0 ? viewers.value(controllerWebSocket).name : QString();
	for(auto it = viewers.cbegin(); it != viewers.cend(); ++it)
	{
		if(it->name.isEmpty()) continue;
		SendSignalLocked(it.key(), QJsonObject{
			{QStringLiteral("type"), QStringLiteral("control_state")},
			{QStringLiteral("hasControl"), controllerWebSocket == it.key()},
			{QStringLiteral("hasOwner"), controllerWebSocket >= 0},
			{QStringLiteral("ownerName"), ownerName},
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
	else for(auto it = viewers.cbegin(); it != viewers.cend(); ++it)
		if(!it->name.isEmpty()) SendSignalLocked(it.key(), message);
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
		const bool codecChanged = codec != streamCodec;
		if(codecChanged || !active)
		{
			videoVps.clear(); videoSps.clear(); videoPps.clear();
		}
		codec = streamCodec;
		sessionActive = active;
		// The console may send its profile header before the connected event.
		if(adaptive && (!active || codecChanged)) { adaptive->Reset(); activeLayers = 0; }
		if(!active) {
			if(audioEncoder) audioEncoder->Reset();
			audioChannels = audioRate = 0;
		}
		if(audioEncoder) audioEncoder->SetBitrate(audioBitrates[0]);
		for(auto it = viewers.begin(); it != viewers.end(); ++it)
		{
			if((!active || codecChanged) && it->pc >= 0)
			{
				peers.append(it->pc);
				it->pc = it->track = it->audioTrack = it->channel = -1;
			}
			it->needsKeyframe = true;
			it->lastState.clear();
			it->inputActive = false;
			it->desired = 0;
			if(!it->name.isEmpty()) SendSignalLocked(it.key(), QJsonObject{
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

void LanShareServer::SetAudioFormat(unsigned int channels, unsigned int rate)
{
	QMutexLocker locker(&rtcMutex);
	if(audioChannels == channels && audioRate == rate) return;
	audioChannels = channels; audioRate = rate;
	if(audioEncoder) audioEncoder->Reset();
}

void LanShareServer::PublishAudioPcm(const int16_t *pcm, size_t frames)
{
	QMutexLocker locker(&rtcMutex);
	if(!audioEncoder || !videoClock.isValid()) return;
	bool enabled = false;
	if(sessionActive) for(const auto &viewer : viewers)
		if(viewer.audioEnabled && viewer.audioTrack >= 0 && rtcIsOpen(viewer.audioTrack)) { enabled = true; break; }
	const qint64 endTick = videoClock.nsecsElapsed() / 1000 * 48 / 1000;
	audioEncoder->Submit(pcm, frames, audioChannels, audioRate, endTick, enabled);
}

void LanShareServer::PublishEncodedAudio(const uint8_t *data, size_t size, uint32_t timestamp)
{
	QMutexLocker locker(&rtcMutex);
	if(!sessionActive || !data || !size) return;
	for(const auto &viewer : viewers)
	{
		if(!viewer.audioEnabled || viewer.audioTrack < 0 || !rtcIsOpen(viewer.audioTrack)) continue;
		if(rtcGetBufferedAmount(viewer.audioTrack) > 16384) continue;
		rtcSetTrackRtpTimestamp(viewer.audioTrack, timestamp);
		rtcSendMessage(viewer.audioTrack, reinterpret_cast<const char *>(data), static_cast<int>(size));
	}
}

bool LanShareServer::CanAdaptVideo() const
{
	const bool hevc = chiaki_codec_is_h265(codec);
	return adaptive && (adaptive->CanDecode(hevc, false) || adaptive->CanDecode(hevc, true));
}

void LanShareServer::PublishVideoSample(const uint8_t *data, size_t size)
{
	if(!data || !size || size > 16*1024*1024) return;
	ChiakiCodec sourceCodec;
	{
		QMutexLocker locker(&rtcMutex);
		sourceCodec = codec;
	}
	if(!adaptive) return;
	const bool hevc = chiaki_codec_is_h265(sourceCodec);
	const auto tick = uint32_t(videoClock.nsecsElapsed() / 1000 * 90 / 1000);
	adaptive->Submit(data, size, hevc, tick);
	if(!adaptive->CanDecode(hevc, false)) PublishPassthrough(data, size, sourceCodec);
}

void LanShareServer::PublishPassthrough(const uint8_t *data, size_t size, ChiakiCodec outputCodec)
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
			const unsigned type = outputCodec == CHIAKI_CODEC_H264 ? data[payload] & 31 : (data[payload] >> 1) & 63;
			QByteArray *parameter = nullptr;
			if(outputCodec == CHIAKI_CODEC_H264)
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
	if(!sessionActive) return;

	QByteArray accessUnit;
	for(auto it = viewers.begin(); it != viewers.end(); ++it)
	{
		if(it->vp8 || it->transcoded || it->track < 0 || !rtcIsOpen(it->track)) continue;
		if(rtcGetBufferedAmount(it->track) > 65536)
		{
			if(!it->needsKeyframe) {
				it->needsKeyframe = true;
				QMetaObject::invokeMethod(this, [this] { RequestVideoKeyframe(); }, Qt::QueuedConnection);
			}
			continue;
		}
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

void LanShareServer::PublishAdaptive(const LanVideoAdaptive::Packet &packet)
{
	QMutexLocker locker(&rtcMutex);
	if(!sessionActive || packet.data.isEmpty()) return;
	const auto now = videoClock.elapsed();
	for(auto it = viewers.begin(); it != viewers.end(); ++it)
	{
		if(!it->transcoded || it->level != packet.level || it->vp8 != packet.vp8 ||
			it->track < 0 || !rtcIsOpen(it->track)) continue;
		if(it->needsKeyframe && !packet.keyframe) continue;
		rtcSetTrackRtpTimestamp(it->track, packet.timestamp);
		if(rtcSendMessage(it->track, packet.data.constData(), packet.data.size()) != RTC_ERR_SUCCESS) {
			it->needsKeyframe = true;
			QMetaObject::invokeMethod(this, [this] { RequestVideoKeyframe(); }, Qt::QueuedConnection);
			continue;
		}
		it->needsKeyframe = false;
		if(it->lastEncoder != int(packet.hardware) || now - it->reportMs >= 2000) {
			it->lastEncoder = int(packet.hardware);
			it->reportMs = now;
			SendSignalLocked(it.key(), QJsonObject{{QStringLiteral("type"), QStringLiteral("encoder")},
				{QStringLiteral("name"), packet.vp8 ? QStringLiteral("VP8") :
					packet.hardware ? QStringLiteral("H.264 · Quick Sync") : QStringLiteral("H.264 · CPU")},
				{QStringLiteral("ms"), packet.processingMs}});
		}
	}
}

void LanShareServer::UpdateQualityLocked()
{
	using Video = LanVideoAdaptive;
	int count = 0;
	for(const auto &viewer : viewers)
		if(viewer.track >= 0 && viewer.transcoded) ++count;
	// Reserve room for audio, tunnel overhead, retransmissions and other traffic.
	// A viewer may request a smaller stream but cannot raise the host budget.
	int floor = 0;
	while(floor+1 < Video::Levels && qint64(Video::Rates[floor])*count > 9000000) ++floor;
	unsigned targets = 0;
	int weakest = 0;
	for(auto it = viewers.begin(); it != viewers.end(); ++it)
	{
		if(it->track < 0 || !it->transcoded) continue;
		const int next = std::max({floor, it->desired, it->limit});
		targets |= Video::Mask(it->vp8, next);
		weakest = std::max(weakest, next);
		if(next == it->level) continue;
		it->level = next;
		it->needsKeyframe = true;
		it->lastEncoder = -1;
		it->changedMs = videoClock.elapsed();
		it->good = it->bad = 0;
		adaptive->ForceKeyframe(Video::Mask(it->vp8, next));
		SendSignalLocked(it.key(), QJsonObject{{QStringLiteral("type"), QStringLiteral("quality_level")},
			{QStringLiteral("height"), Video::Heights[next]}});
	}
	if(adaptive) adaptive->SetTargets(targets);
	if(targets && !activeLayers) {
		lastIdrMs = videoClock.elapsed();
		emit VideoKeyframeRequested();
	}
	activeLayers = targets;
	if(audioEncoder) audioEncoder->SetBitrate(audioBitrates[weakest]);
}

void LanShareServer::HandleQualityLocked(int ws, const QJsonObject &message)
{
	auto it = viewers.find(ws);
	if(!sessionActive || it == viewers.end() || it->track < 0 || !it->transcoded) return;
	const double fps = message.value(QStringLiteral("fps")).toDouble(-1);
	const double loss = message.value(QStringLiteral("loss")).toDouble(0);
	const double jitter = message.value(QStringLiteral("jitter")).toDouble(0);
	const double rtt = message.value(QStringLiteral("rtt")).toDouble(0);
	const double buffer = message.value(QStringLiteral("buffer")).toDouble(0);
	if(fps < 0 || fps > 240 || loss < 0 || loss > 1 || jitter < 0 || rtt < 0 || buffer < 0) return;
	const auto now = videoClock.elapsed();
	if(now - it->statsMs < 350) return;
	it->statsMs = now;
	// A long but stable route is not itself congestion. Watch for growth above
	// this viewer's minimum RTT, and slowly forget an obsolete baseline.
	if(rtt > 0) it->minRtt = it->minRtt > 0 ? std::min(rtt, it->minRtt + 0.001) : rtt;
	const double extra = std::max(0.0, rtt - it->minRtt);
	// The first report after switching can still describe the old stream,
	// especially while a high-RTT receiver is discarding its old jitter buffer.
	const auto elapsed = now - it->changedMs;
	if(elapsed < 1500) return;
	const bool stalled = (fps < 10 && loss > .12) || loss > .25;
	const bool severe = fps < 15 || loss > .08 || jitter > .12 || (extra > .18 && buffer > .09);
	const bool poor = severe || fps < 25 || loss > .02 || jitter > .055 ||
		(extra > .065 && (buffer > .065 || jitter > .025)) || (buffer > .16 && loss > .005);
	if(poor) { ++it->bad; it->good = std::max(0, it->good - 3); }
	else {
		it->bad = 0;
		if(fps >= 27 && loss < .012 && jitter < .035 && extra < .05) ++it->good;
		else it->good = std::max(0, it->good - 1);
	}
	const int last = LanVideoAdaptive::Levels - 1;
	if(stalled) {
		// When decoded video stops, use the payload that actually got through.
		// Skip levels that cannot fit, reserving room for retransmissions.
		const int kbps = std::clamp(message.value(QStringLiteral("kbps")).toInt(), 0, 100000);
		it->desired = std::min(last, it->level + (loss > .25 ? 2 : 1));
		if(kbps > 0)
			while(it->desired < last && LanVideoAdaptive::Rates[it->desired] > kbps*720)
				++it->desired;
		else it->desired = std::min(last, it->level + 2);
	} else if((severe && it->bad >= 2 && elapsed >= 2200) || (it->bad >= 3 && elapsed >= 2700))
		it->desired = std::min(last, it->level + (severe ? 2 : 1));
	else if(it->good >= 9 && elapsed >= 12000 && it->desired > 0)
		it->desired--;
	else return;
	it->good = it->bad = 0;
	UpdateQualityLocked();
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
		if(it->name.isEmpty())
		{
			static const QRegularExpression invalidCharacters(QStringLiteral("[\\p{Cc}\\p{Cf}\\p{Cs}]"));
			const QString raw = object.value(QStringLiteral("name")).toString();
			const QString name = raw.simplified().normalized(QString::NormalizationForm_C);
			QString error;
			if(name.isEmpty() || name.size() > 24 || raw.contains(invalidCharacters))
				error = tr("Enter a name of up to 24 characters.");
			else for(auto viewer = viewers.cbegin(); viewer != viewers.cend(); ++viewer)
			{
				if(viewer.key() != ws && viewer->name.compare(name, Qt::CaseInsensitive) == 0)
				{
					error = tr("That name is already in use. Choose another.");
					break;
				}
			}
			if(!error.isEmpty())
			{
				SendSignalLocked(ws, QJsonObject{{QStringLiteral("type"), QStringLiteral("join_error")},
					{QStringLiteral("message"), error}});
				return;
			}
			it->name = name;
			it->limit = std::clamp(object.value(QStringLiteral("limit")).toInt(), 0, LanVideoAdaptive::Levels-1);
			it->audioEnabled = object.value(QStringLiteral("audio")).toBool(true);
		}
		SendSignalLocked(ws, QJsonObject{
			{QStringLiteral("type"), sessionActive ? QStringLiteral("ready") : QStringLiteral("status")},
			{QStringLiteral("name"), it->name},
			{QStringLiteral("message"), sessionActive ? QStringLiteral("Connected") : QStringLiteral("No console session connected")}});
		BroadcastControlStateLocked();
		SendSignalLocked(ws, QJsonObject{{QStringLiteral("type"), QStringLiteral("quality_level")},
			{QStringLiteral("height"), CanAdaptVideo() ? LanVideoAdaptive::Heights[it->limit] : 0}});
		return;
	}
	if(it->name.isEmpty()) return;
	if(type == QStringLiteral("playback")) {
		const int limit = std::clamp(object.value(QStringLiteral("limit")).toInt(), 0, LanVideoAdaptive::Levels-1);
		it->audioEnabled = object.value(QStringLiteral("audio")).toBool(true);
		if(limit != it->limit) {
			it->limit = limit;
			it->desired = 0;
			UpdateQualityLocked();
		}
		return;
	}
	if(type == QStringLiteral("quality")) { HandleQualityLocked(ws, object); return; }
	if(type == QStringLiteral("take_control"))
	{
		if(controllerWebSocket != ws)
		{
			ReleaseControlLocked();
			controllerWebSocket = ws;
			++controlGeneration;
			it->lastInputMs = 0;
			it->hasSequence = it->inputActive = false;
			it->lastState.clear();
			it->inputTokens = 16;
			inputTimer.start();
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
		it->pc = it->track = it->audioTrack = it->channel = -1;
		UpdateQualityLocked();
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
	bool h264Ready, vp8Ready;
	{
		QMutexLocker locker(&rtcMutex);
		auto it = viewers.find(ws);
		if(it == viewers.end() || !sessionActive || it->pc >= 0) return;
		streamCodec = codec;
		h264Ready = adaptive && adaptive->CanDecode(chiaki_codec_is_h265(codec), false);
		vp8Ready = adaptive && adaptive->CanDecode(chiaki_codec_is_h265(codec), true);
		if(h264Ready) profilePrefix = "42e0";
		else if(streamCodec == CHIAKI_CODEC_H264 && videoSps.size() >= 8) profilePrefix = videoSps.mid(5, 2).toHex();
	}
	auto fail = [this, ws](int pc, const QString &reason) {
		{
			QMutexLocker locker(&rtcMutex);
			auto it = viewers.find(ws);
			if(it != viewers.end() && it->pc == pc)
			{
				it->pc = it->track = it->audioTrack = it->channel = -1;
				UpdateQualityLocked();
				it->needsKeyframe = true;
			}
			SendSignalLocked(ws, QJsonObject{{QStringLiteral("type"), QStringLiteral("stream_error")},
				{QStringLiteral("message"), reason}});
		}
		DisposeLanObjects(-1, pc);
	};
	BrowserVideoOffer offer;
	bool vp8 = false, transcoded = false;
	bool hevcTrack = false;
	if(h264Ready || streamCodec == CHIAKI_CODEC_H264) {
		offer = ParseBrowserVideoOffer(sdp, "H264/90000", true, profilePrefix);
		transcoded = h264Ready;
	}
	if(offer.payloadType < 0 && vp8Ready) {
		offer = ParseBrowserVideoOffer(sdp, "VP8/90000", false, {});
		vp8 = transcoded = offer.payloadType >= 0;
	}
	if(offer.payloadType < 0 && !h264Ready && chiaki_codec_is_h265(streamCodec)) {
		offer = ParseBrowserVideoOffer(sdp, "H265/90000", false, {});
		transcoded = false;
		hevcTrack = offer.payloadType >= 0;
	}
	if(offer.payloadType < 0)
	{
		fail(-1, tr("Browser offer has no compatible video codec"));
		return;
	}
	rtcConfiguration config = {};
	config.mtu = 1200;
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
		it->vp8 = vp8;
		it->transcoded = transcoded;
		it->level = -1;
		it->bad = it->good = 0; // Keep this viewer's adapted limit across a resync.
		it->statsMs = it->changedMs = 0;
		it->minRtt = 0;
	}
	rtcSetUserPointer(pc, this);
	rtcSetGatheringStateChangeCallback(pc, GatheringStateChanged);
	rtcSetDataChannelCallback(pc, DataChannelOpened);
	rtcSetStateChangeCallback(pc, PeerStateChanged);

	rtcTrackInit trackInit = {};
	trackInit.direction = RTC_DIRECTION_SENDONLY;
	trackInit.codec = vp8 ? RTC_CODEC_VP8 : hevcTrack ? RTC_CODEC_H265 : RTC_CODEC_H264;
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
		UpdateQualityLocked();
	}
	rtcPacketizerInit packetizer = {};
	packetizer.ssrc = trackInit.ssrc;
	packetizer.cname = "chiaki-lan-share";
	packetizer.payloadType = offer.payloadType;
	packetizer.clockRate = 90000;
	packetizer.maxFragmentSize = 1160; // Leave space for RTP, SRTP, UDP and IPv6 within a 1280-byte MTU.
	packetizer.nalSeparator = RTC_NAL_SEPARATOR_START_SEQUENCE;
	const int packetizerResult = vp8 ? rtcSetVP8Packetizer(track, &packetizer) :
		hevcTrack ? rtcSetH265Packetizer(track, &packetizer) : rtcSetH264Packetizer(track, &packetizer);
	if(packetizerResult != RTC_ERR_SUCCESS) { fail(pc, tr("Could not initialize browser video")); return; }
	rtcChainRtcpSrReporter(track);
	// Keep approximately one round trip at 720p on a 200 ms link.
	// A long resend history can crowd out the replacement keyframe on a rate drop.
	rtcChainRtcpNackResponder(track, 72);
	rtcSetUserPointer(track, this);
	rtcChainPliHandler(track, VideoPli);
	const BrowserAudioOffer audioOffer = ParseBrowserAudioOffer(sdp);
	if(audioOffer.payloadType >= 0)
	{
		rtcTrackInit audioInit = {};
		audioInit.direction = RTC_DIRECTION_SENDONLY;
		audioInit.codec = RTC_CODEC_OPUS;
		audioInit.payloadType = audioOffer.payloadType;
		audioInit.ssrc = QRandomGenerator::global()->generate();
		audioInit.mid = audioOffer.mid.constData();
		audioInit.name = "Chiaki audio";
		audioInit.msid = "chiaki-lan";
		audioInit.trackId = "chiaki-audio";
		audioInit.profile = "minptime=10;useinbandfec=1;sprop-stereo=1";
		const int audioTrack = rtcAddTrackEx(pc, &audioInit);
		if(audioTrack < 0) { fail(pc, tr("Could not create the browser audio track")); return; }
		rtcPacketizerInit audioPacketizer = {};
		audioPacketizer.ssrc = audioInit.ssrc;
		audioPacketizer.cname = "chiaki-lan-share";
		audioPacketizer.payloadType = audioOffer.payloadType;
		audioPacketizer.clockRate = 48000;
		if(rtcSetOpusPacketizer(audioTrack, &audioPacketizer) != RTC_ERR_SUCCESS) {
			fail(pc, tr("Could not initialize browser audio")); return;
		}
		rtcChainRtcpSrReporter(audioTrack);
		QMutexLocker locker(&rtcMutex);
		auto it = viewers.find(ws);
		if(it == viewers.end() || it->pc != pc) { locker.unlock(); DisposeLanObjects(-1, pc); return; }
		it->audioTrack = audioTrack;
	}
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
		UpdateQualityLocked();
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
	viewers[ws].hasSequence = viewers[ws].inputActive = false;
	viewers[ws].lastState.clear();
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
	// Full little-endian state, never a delta. Losing a packet cannot change
	// the interpretation of the next one. Sequence order survives wraparound.
	if(size != 20 || !message) return;
	const auto *p = reinterpret_cast<const uchar *>(message);
	const auto epoch = qFromLittleEndian<quint32>(p);
	const auto sequence = qFromLittleEndian<quint32>(p + 4);
	QMutexLocker locker(&rtcMutex);
	const int ws = ViewerForChannelLocked(dc);
	if(ws < 0 || ws != controllerWebSocket || epoch != quint32(controlGeneration)) return;
	auto &viewer = viewers[ws];
	const quint32 delta = sequence - viewer.lastSequence;
	if(viewer.hasSequence && (!delta || delta >= 0x80000000u)) return;
	const auto now = videoClock.elapsed();
	// Allow a short burst for simultaneous button edges without flooding Qt.
	const auto ticks = (now - viewer.tokenTime) / 5;
	if(ticks > 0) {
		viewer.inputTokens = int(std::min<qint64>(16, viewer.inputTokens + ticks));
		viewer.tokenTime += ticks * 5;
	}
	if(viewer.inputTokens <= 0) return;
	--viewer.inputTokens;
	viewer.hasSequence = true;
	viewer.lastSequence = sequence;
	viewer.lastInputMs = now;
	if(viewer.lastState.size() == 12 && !memcmp(viewer.lastState.constData(), p+8, 12)) return;
	viewer.lastState = QByteArray(message+8, 12);
	viewer.inputActive = std::any_of(p+8, p+20, [](uchar b) { return b != 0; });
	const auto axis = [p](int offset) { return std::max(-32767, int(qFromLittleEndian<qint16>(p+offset))); };
	emit ControllerInput(qFromLittleEndian<quint16>(p+8), axis(10), axis(12), axis(14), axis(16), p[18], p[19]);
}

void LanShareServer::CheckInputTimeout()
{
	QMutexLocker locker(&rtcMutex);
	auto it = viewers.find(controllerWebSocket);
	if(it == viewers.end() || !it->inputActive || videoClock.elapsed() - it->lastInputMs < 450) return;
	it->inputActive = false;
	it->lastState.clear();
	emit ControllerInput(0, 0, 0, 0, 0, 0, 0);
}

void LanShareServer::RequestVideoKeyframe()
{
	bool waiting = false, requestSource = false;
	{
		QMutexLocker locker(&rtcMutex);
		const auto now = videoClock.elapsed();
		unsigned refresh = 0;
		for(const auto &viewer : viewers)
		{
			if(viewer.pc < 0 || !viewer.needsKeyframe) continue;
			waiting = true;
			if(viewer.track < 0 || !rtcIsOpen(viewer.track)) continue;
			if(!viewer.transcoded || viewer.level < 0 || (viewer.lastEncoder < 0 && now-viewer.changedMs > 700)) {
				requestSource = true;
				continue;
			}
			const int index = viewer.level + (viewer.vp8 ? LanVideoAdaptive::Levels : 0);
			if(!layerRefresh[index] || now - layerRefresh[index] >= 350) {
				layerRefresh[index] = now;
				refresh |= 1u << index;
			}
		}
		if(refresh && adaptive) adaptive->ForceKeyframe(refresh);
		if(requestSource && now - lastIdrMs >= 700) lastIdrMs = now;
		else requestSource = false;
	}
	if(waiting && !keyframeTimer.isActive()) keyframeTimer.start();
	if(!waiting) keyframeTimer.stop();
	if(requestSource) emit VideoKeyframeRequested();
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
		viewer.pc = viewer.track = viewer.audioTrack = viewer.channel = -1;
		UpdateQualityLocked();
		viewer.needsKeyframe = true;
		if(controllerWebSocket == ws) { ReleaseControlLocked(); BroadcastControlStateLocked(); }
		SendSignalLocked(ws, QJsonObject{{QStringLiteral("type"), QStringLiteral("stream_error")},
			{QStringLiteral("message"), QStringLiteral("Video connection lost")}});
	}
	DisposeLanObjects(-1, pc);
	RequestVideoKeyframe();
}
