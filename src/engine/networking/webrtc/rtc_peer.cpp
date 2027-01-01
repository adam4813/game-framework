// peer.hpp on libdatachannel. Its callbacks run on its own threads, and hold the sink and a channel, never anything that
// an end owns, so one that is running while an end is destroyed touches nothing of it.

#include <algorithm>
#include <array>
#include <cctype>
#include <exception>
#include <format>
#include <ranges>
#include <thread>
#include <utility>
#include <variant>

#include <rtc/rtc.hpp>

#include "peer.hpp"

namespace engine::networking::webrtc {

namespace {

// libdatachannel looks each host name up on a detached thread of its own, so the peer's candidates are counted.
constexpr int kMostRemoteCandidates = 32;
constexpr int kMostLocalNames = 4;

// Whether a candidate's address, its fifth word, is a `.local` name.
bool IsLocalName(const std::string& candidate) {
	auto words = std::views::split(candidate, ' ') | std::views::drop(4);
	if (words.begin() == words.end()) {
		return false;
	}
	std::string address(std::string_view(*words.begin()));
	std::ranges::transform(address, address.begin(), [](const unsigned char c) {
		return static_cast<char>(std::tolower(c));
	});
	return address.ends_with(".local");
}

class RtcPeer final : public IPeer {
public:
	RtcPeer(const PeerConfig& config, std::shared_ptr<IPeerSink> sink) : sink(std::move(sink)), offers(config.offers) {
		rtc::Configuration configuration;
		configuration.maxMessageSize = config.receiveLimit;
		if (!config.bindAddress.empty()) {
			configuration.bindAddress = config.bindAddress;
		}
		for (const IceServer& server : config.iceServers) {
			for (const std::string& url : server.urls) {
				try {
					rtc::IceServer parsed(url);
					parsed.username = server.username;
					parsed.password = server.credential;
					configuration.iceServers.push_back(std::move(parsed));
				}
				catch (const std::exception&) {
					// A URL it can't read is left out; the others still work.
				}
			}
		}
		connection = std::make_shared<rtc::PeerConnection>(configuration);
		Listen();
		// Creating the first channel makes the offer.
		if (offers) {
			OpenLanes();
		}
	}

	~RtcPeer() override {
		// Each of these waits for a callback that is running.
		connection->resetCallbacks();
		for (const auto& channel : lanes) {
			if (channel) {
				channel->resetCallbacks();
			}
		}
		try {
			connection->close();
		}
		catch (const std::exception&) {
			// A destructor has nowhere to report it.
		}
	}

	RtcPeer(const RtcPeer&) = delete;
	RtcPeer& operator=(const RtcPeer&) = delete;

	bool SetRemoteDescription(const SignalDescription& description) override {
		try {
			rtc::Description parsed(description.sdp, description.kind);
			// Taken out, so that the library doesn't add them past the limits.
			auto candidates = parsed.extractCandidates();
			connection->setRemoteDescription(std::move(parsed));
			// Both sides name the same two channels in advance, so the answering one makes its own once it has an offer.
			if (!offers && !lanes[0]) {
				OpenLanes();
			}
			for (auto& candidate : candidates) {
				Add(std::move(candidate));
			}
			return true;
		}
		catch (const std::exception&) {
			return false;
		}
	}

	void AddRemoteCandidate(const SignalCandidate& candidate) override {
		try {
			Add(rtc::Candidate(candidate.candidate, candidate.mid));
		}
		catch (const std::exception&) {
			// The other candidates may still work.
		}
	}

	bool Send(const Lane lane, const std::span<const std::byte> payload) override {
		try {
			const auto& channel = lanes[static_cast<std::size_t>(lane)];
			if (!channel) {
				return false;
			}
			channel->send(payload.data(), payload.size()); // false only says it is queued
			return true;
		}
		catch (const std::exception&) {
			return false;
		}
	}

	bool SendText(const std::string_view text) override {
		try {
			if (!lanes[0]) {
				return false;
			}
			lanes[0]->send(std::string(text));
			return true;
		}
		catch (const std::exception&) {
			return false;
		}
	}

	std::size_t Buffered() const override {
		std::size_t buffered = 0;
		for (const auto& channel : lanes) {
			buffered += channel ? channel->bufferedAmount() : 0;
		}
		return buffered;
	}

	std::size_t RemoteReceiveLimit() const override { return connection->remoteMaxMessageSize(); }

	std::optional<std::string> RemoteAddress() const override {
		rtc::Candidate local;
		rtc::Candidate remote;
		if (!connection->getSelectedCandidatePair(&local, &remote)) {
			return std::nullopt;
		}
		const auto address = remote.address();
		const auto port = remote.port();
		if (!address || !port) {
			return std::nullopt;
		}
		return address->contains(':') ? std::format("[{}]:{}", *address, *port) : std::format("{}:{}", *address, *port);
	}

	void Close() override {
		try {
			connection->close();
		}
		catch (const std::exception&) {
			// It is destroyed at its deadline whatever happened here.
		}
	}

	bool Closed() const override { return connection->state() == rtc::PeerConnection::State::Closed; }

private:
	void Add(rtc::Candidate candidate) {
		if (remoteCandidates >= kMostRemoteCandidates) {
			return;
		}
		// Simple succeeds for a numeric address, which needs no lookup. Only an answering end is picky about names.
		if (!candidate.resolve(rtc::Candidate::ResolveMode::Simple) && !offers) {
			if (localNames >= kMostLocalNames || !IsLocalName(candidate.candidate())) {
				return;
			}
			++localNames;
		}
		++remoteCandidates;
		try {
			connection->addRemoteCandidate(std::move(candidate));
		}
		catch (const std::exception&) {
			// The other candidates may still work.
		}
	}

	void Listen() {
		connection->onLocalDescription([sink = sink](const rtc::Description& description) {
			sink->OnDescription({.kind = description.typeString(), .sdp = std::string(description)});
		});
		connection->onLocalCandidate([sink = sink](const rtc::Candidate& candidate) {
			sink->OnCandidate({.candidate = candidate.candidate(), .mid = candidate.mid()});
		});
		connection->onIceStateChange([sink = sink](const rtc::PeerConnection::IceState state) {
			if (state == rtc::PeerConnection::IceState::Failed) {
				sink->OnClosed("no route to the peer was found", DisconnectKind::NoRoute);
			}
		});
		connection->onStateChange([sink = sink](const rtc::PeerConnection::State state) {
			if (state == rtc::PeerConnection::State::Failed) {
				sink->OnClosed("the connection failed", DisconnectKind::Other);
			}
			else if (state == rtc::PeerConnection::State::Disconnected || state == rtc::PeerConnection::State::Closed) {
				sink->OnClosed("the connection was lost", DisconnectKind::Other);
			}
		});
		// The two Lanes are named in advance, so a channel that is announced is one neither of them.
		connection->onDataChannel([sink = sink](const std::shared_ptr<rtc::DataChannel>&) {
			sink->OnViolation("it opened a channel of its own");
		});
	}

	void OpenLanes() {
		for (const Lane lane : {Lane::Reliable, Lane::Unreliable}) {
			rtc::DataChannelInit init;
			init.negotiated = true;
			init.id = static_cast<std::uint16_t>(lane);
			if (lane == Lane::Unreliable) {
				init.reliability.unordered = true;
				init.reliability.maxRetransmits = 0;
			}
			auto channel =
				connection->createDataChannel(lane == Lane::Reliable ? "reliable" : "unreliable", std::move(init));
			channel->onOpen([sink = sink, lane] { sink->OnOpen(lane); });
			channel->onClosed([sink = sink] { sink->OnClosed("the connection was lost", DisconnectKind::Other); });
			channel->onMessage([sink = sink, lane, weak = std::weak_ptr(channel)](const rtc::message_variant& message) {
				if (const auto* binary = std::get_if<rtc::binary>(&message)) {
					sink->OnMessage(lane, *binary);
					return;
				}
				if (lane != Lane::Reliable) {
					sink->OnViolation("it sent something that isn't a Message");
					return;
				}
				const auto answer = sink->OnText(std::get<std::string>(message));
				if (const auto channel = weak.lock(); answer && channel) {
					try {
						channel->send(*answer);
					}
					catch (const std::exception&) {
						// It closed meanwhile.
					}
				}
			});
			lanes[static_cast<std::size_t>(lane)] = std::move(channel);
		}
	}

	const std::shared_ptr<IPeerSink> sink;
	const bool offers;
	int remoteCandidates{0};
	int localNames{0};
	std::shared_ptr<rtc::PeerConnection> connection;
	// By Lane.
	std::array<std::shared_ptr<rtc::DataChannel>, 2> lanes;
};

} // namespace

std::unique_ptr<IPeer> MakePeer(const PeerConfig& config, std::shared_ptr<IPeerSink> sink) {
	try {
		return std::make_unique<RtcPeer>(config, std::move(sink));
	}
	catch (const std::exception&) {
		return nullptr;
	}
}

// libdatachannel delivers on threads of its own, so this one can wait.
void CloseWhenDelivered(std::vector<Lingering> peers, const std::chrono::milliseconds limit) {
	const auto deadline = std::chrono::steady_clock::now() + limit;
	// Destroying a peer closes it.
	while (std::erase_if(peers, [](const Lingering& lingering) { return lingering.delivered(); }),
		   !peers.empty() && std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds{1});
	}
}

} // namespace engine::networking::webrtc
