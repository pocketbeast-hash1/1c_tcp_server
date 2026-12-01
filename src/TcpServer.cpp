#include "TcpServer.h"

#include <cerrno>
#include <chrono>
#include <cstring>

namespace
{
	/// Таблица CP1251 -> Unicode для байтов 0x80..0xFF (0x00..0x7F совпадает с ASCII).
	const uint16_t kCp1251High[128] =
	{
		0x0402, 0x0403, 0x201A, 0x0453, 0x201E, 0x2026, 0x2020, 0x2021,
		0x20AC, 0x2030, 0x0409, 0x2039, 0x040A, 0x040C, 0x040B, 0x040F,
		0x0452, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
		0x0098, 0x2122, 0x0459, 0x203A, 0x045A, 0x045C, 0x045B, 0x045F,
		0x00A0, 0x040E, 0x045E, 0x0408, 0x00A4, 0x0490, 0x00A6, 0x00A7,
		0x0401, 0x00A9, 0x0404, 0x00AB, 0x00AC, 0x00AD, 0x00AE, 0x0407,
		0x00B0, 0x00B1, 0x0406, 0x0456, 0x0491, 0x00B5, 0x00B6, 0x00B7,
		0x0451, 0x2116, 0x0454, 0x00BB, 0x0458, 0x0405, 0x0455, 0x00BF,
		0x0410, 0x0411, 0x0412, 0x0413, 0x0414, 0x0415, 0x0416, 0x0417,
		0x0418, 0x0419, 0x041A, 0x041B, 0x041C, 0x041D, 0x041E, 0x041F,
		0x0420, 0x0421, 0x0422, 0x0423, 0x0424, 0x0425, 0x0426, 0x0427,
		0x0428, 0x0429, 0x042A, 0x042B, 0x042C, 0x042D, 0x042E, 0x042F,
		0x0430, 0x0431, 0x0432, 0x0433, 0x0434, 0x0435, 0x0436, 0x0437,
		0x0438, 0x0439, 0x043A, 0x043B, 0x043C, 0x043D, 0x043E, 0x043F,
		0x0440, 0x0441, 0x0442, 0x0443, 0x0444, 0x0445, 0x0446, 0x0447,
		0x0448, 0x0449, 0x044A, 0x044B, 0x044C, 0x044D, 0x044E, 0x044F
	};

	const char16_t kBase64Alphabet[] = u"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

	bool IsAscii(const char* data, size_t size)
	{
		for (size_t i = 0; i < size; ++i)
		{
			if (static_cast<unsigned char>(data[i]) >= 0x80) return false;
		}
		return true;
	}

	void Base64Encode(const char* data, size_t size, std::u16string& out)
	{
		out.resize(((size + 2) / 3) * 4);
		size_t in = 0;
		size_t pos = 0;
		while (in + 2 < size)
		{
			uint32_t value = (static_cast<uint32_t>(static_cast<unsigned char>(data[in])) << 16)
				| (static_cast<uint32_t>(static_cast<unsigned char>(data[in + 1])) << 8)
				| static_cast<uint32_t>(static_cast<unsigned char>(data[in + 2]));
			out[pos++] = kBase64Alphabet[(value >> 18) & 0x3F];
			out[pos++] = kBase64Alphabet[(value >> 12) & 0x3F];
			out[pos++] = kBase64Alphabet[(value >> 6) & 0x3F];
			out[pos++] = kBase64Alphabet[value & 0x3F];
			in += 3;
		}
		size_t rest = size - in;
		if (rest == 1)
		{
			uint32_t value = static_cast<uint32_t>(static_cast<unsigned char>(data[in])) << 16;
			out[pos++] = kBase64Alphabet[(value >> 18) & 0x3F];
			out[pos++] = kBase64Alphabet[(value >> 12) & 0x3F];
			out[pos++] = u'=';
			out[pos++] = u'=';
		}
		else if (rest == 2)
		{
			uint32_t value = (static_cast<uint32_t>(static_cast<unsigned char>(data[in])) << 16)
				| (static_cast<uint32_t>(static_cast<unsigned char>(data[in + 1])) << 8);
			out[pos++] = kBase64Alphabet[(value >> 18) & 0x3F];
			out[pos++] = kBase64Alphabet[(value >> 12) & 0x3F];
			out[pos++] = kBase64Alphabet[(value >> 6) & 0x3F];
			out[pos++] = u'=';
		}
		out.resize(pos);
	}

	void Utf8ToUtf16(const char* data, size_t size, std::u16string& out)
	{
		size_t i = 0;
		while (i < size)
		{
			unsigned char first = static_cast<unsigned char>(data[i]);
			if (first < 0x80)
			{
				out.push_back(static_cast<char16_t>(first));
				++i;
				continue;
			}
			uint32_t code = 0;
			size_t extra = 0;
			if ((first & 0xE0) == 0xC0) { code = first & 0x1F; extra = 1; }
			else if ((first & 0xF0) == 0xE0) { code = first & 0x0F; extra = 2; }
			else if ((first & 0xF8) == 0xF0) { code = first & 0x07; extra = 3; }
			else { out.push_back(0xFFFD); ++i; continue; }
			if (i + extra >= size) { out.push_back(0xFFFD); break; }
			bool valid = true;
			for (size_t k = 1; k <= extra; ++k)
			{
				unsigned char next = static_cast<unsigned char>(data[i + k]);
				if ((next & 0xC0) != 0x80) { valid = false; break; }
				code = (code << 6) | (next & 0x3F);
			}
			if (!valid) { out.push_back(0xFFFD); ++i; continue; }
			i += extra + 1;
			if (code < 0x10000)
			{
				out.push_back(static_cast<char16_t>(code));
			}
			else
			{
				code -= 0x10000;
				out.push_back(static_cast<char16_t>(0xD800 + (code >> 10)));
				out.push_back(static_cast<char16_t>(0xDC00 + (code & 0x3FF)));
			}
		}
	}

	unsigned char Cp1251FromChar(char16_t symbol)
	{
		if (symbol < 0x80) return static_cast<unsigned char>(symbol);
		for (unsigned char i = 0; i < 128; ++i)
		{
			if (kCp1251High[i] == symbol) return static_cast<unsigned char>(i + 0x80);
		}
		return '?';
	}

	void Utf16ToUtf8(const std::u16string& text, std::string& out)
	{
		for (size_t i = 0; i < text.size(); ++i)
		{
			uint32_t code = static_cast<uint16_t>(text[i]);
			if (code >= 0xD800 && code <= 0xDBFF && i + 1 < text.size())
			{
				uint32_t low = static_cast<uint16_t>(text[i + 1]);
				if (low >= 0xDC00 && low <= 0xDFFF)
				{
					code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
					++i;
				}
			}
			if (code < 0x80)
			{
				out.push_back(static_cast<char>(code));
			}
			else if (code < 0x800)
			{
				out.push_back(static_cast<char>(0xC0 | (code >> 6)));
				out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
			}
			else if (code < 0x10000)
			{
				out.push_back(static_cast<char>(0xE0 | (code >> 12)));
				out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
				out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
			}
			else
			{
				out.push_back(static_cast<char>(0xF0 | (code >> 18)));
				out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
				out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
				out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
			}
		}
	}

	const char* FindDelimiter(const char* data, size_t size, const std::string& delimiter)
	{
		if (size < delimiter.size()) return nullptr;
		if (delimiter.size() == 1)
		{
			return static_cast<const char*>(std::memchr(data, delimiter[0], size));
		}
		const char* last = data + size - delimiter.size() + 1;
		const char* first = delimiter.data();
		for (const char* p = data; p < last; ++p)
		{
			if (*p == *first && std::memcmp(p, first, delimiter.size()) == 0) return p;
		}
		return nullptr;
	}

	std::u16string ToU16(uint64_t value)
	{
		std::string text = std::to_string(value);
		return std::u16string(text.begin(), text.end());
	}

	bool EnsureSockets(std::string& error)
	{
#ifdef _WINDOWS
		static std::once_flag once;
		static int result = 0;
		std::call_once(once, []()
			{
				WSADATA data;
				result = WSAStartup(MAKEWORD(2, 2), &data);
			});
		if (result != 0)
		{
			error = "Не удалось инициализировать Winsock, код " + std::to_string(result);
			return false;
		}
#else
		(void)error;
#endif
		return true;
	}

	std::string SocketErrorMessage()
	{
#ifdef _WINDOWS
		return "код " + std::to_string(WSAGetLastError());
#else
		return std::strerror(errno);
#endif
	}
}

bool ParseTcpEncoding(const std::u16string& name, TcpEncoding& value)
{
	std::u16string key;
	for (char16_t symbol : name)
	{
		if (symbol == u'-' || symbol == u'_' || symbol == u' ' || symbol == u'\t') continue;
		if (symbol >= u'a' && symbol <= u'z') symbol = static_cast<char16_t>(symbol - u'a' + u'A');
		key.push_back(symbol);
	}
	if (key == u"UTF8" || key.empty()) { value = TcpEncoding::Utf8; return true; }
	if (key == u"CP1251" || key == u"WINDOWS1251" || key == u"ANSI" || key == u"1251") { value = TcpEncoding::Cp1251; return true; }
	if (key == u"BASE64" || key == u"B64") { value = TcpEncoding::Base64; return true; }
	return false;
}

const char16_t* TcpEncodingName(TcpEncoding value)
{
	switch (value)
	{
	case TcpEncoding::Cp1251: return u"CP1251";
	case TcpEncoding::Base64: return u"BASE64";
	default: return u"UTF-8";
	}
}

void BytesToUtf16(const char* data, size_t size, TcpEncoding encoding, std::u16string& out)
{
	out.clear();
	if (size == 0) return;

	switch (encoding)
	{
	case TcpEncoding::Base64:
		Base64Encode(data, size, out);
		return;

	case TcpEncoding::Cp1251:
	{
		out.resize(size);
		for (size_t i = 0; i < size; ++i)
		{
			unsigned char symbol = static_cast<unsigned char>(data[i]);
			out[i] = symbol < 0x80 ? static_cast<char16_t>(symbol) : static_cast<char16_t>(kCp1251High[symbol - 0x80]);
		}
		return;
	}

	default:
		break;
	}

	// UTF-8: ASCII (типовой случай для протоколов обмена) расширяется без обращений к ОС.
	if (IsAscii(data, size))
	{
		out.resize(size);
		for (size_t i = 0; i < size; ++i)
		{
			out[i] = static_cast<char16_t>(static_cast<unsigned char>(data[i]));
		}
		return;
	}

#ifdef _WINDOWS
	int length = MultiByteToWideChar(CP_UTF8, 0, data, static_cast<int>(size), nullptr, 0);
	if (length > 0)
	{
		out.resize(static_cast<size_t>(length));
		MultiByteToWideChar(CP_UTF8, 0, data, static_cast<int>(size),
			reinterpret_cast<wchar_t*>(&out[0]), length);
		return;
	}
#endif
	out.reserve(size);
	Utf8ToUtf16(data, size, out);
}

std::string Utf16ToBytes(const std::u16string& text, TcpEncoding encoding)
{
	std::string result;
	if (encoding == TcpEncoding::Base64)
	{
		// В режиме BASE64 разделитель задаётся «сырыми» байтами: младший байт каждого символа.
		result.resize(text.size());
		for (size_t i = 0; i < text.size(); ++i)
		{
			result[i] = static_cast<char>(text[i] & 0xFF);
		}
		return result;
	}
	if (encoding == TcpEncoding::Cp1251)
	{
		result.resize(text.size());
		for (size_t i = 0; i < text.size(); ++i)
		{
			result[i] = static_cast<char>(Cp1251FromChar(text[i]));
		}
		return result;
	}
	result.reserve(text.size());
	Utf16ToUtf8(text, result);
	return result;
}

struct TcpServer::Client
{
	tcp_socket_t socket = tcp_invalid_socket;
	uint64_t id = 0;
	std::u16string eventSource;
	std::string delimiter;
	std::string pending;
	std::vector<char> buffer;
	std::u16string text;
	TcpEncoding encoding = TcpEncoding::Utf8;
	size_t maxMessageSize = 1024 * 1024;
	std::atomic<bool> closing{ false };
};

TcpServer::TcpServer(std::shared_ptr<IDataSink> sink) : sink_(std::move(sink))
{
}

TcpServer::~TcpServer()
{
	Stop();
}

bool TcpServer::Start(Options options)
{
	std::lock_guard<std::mutex> stopLock(stopMutex_);
	if (running_.load())
	{
		SetError("Сервер уже запущен");
		return false;
	}

	std::string error;
	if (!EnsureSockets(error))
	{
		SetError(error);
		return false;
	}

	if (options.port <= 0 || options.port > 65535)
	{
		SetError("Неверный порт: " + std::to_string(options.port));
		return false;
	}
	if (options.address.empty()) options.address = "0.0.0.0";
	if (options.bufferSize < 1024) options.bufferSize = 1024;
	if (options.maxClients < 1) options.maxClients = 1;
	if (options.maxMessageSize < options.bufferSize) options.maxMessageSize = options.bufferSize;
	options_ = std::move(options);
	passClientId_.store(options_.passClientId);

	addrinfo hints = {};
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	hints.ai_protocol = IPPROTO_TCP;
	hints.ai_flags = AI_PASSIVE;

	std::string port = std::to_string(options_.port);
	addrinfo* addresses = nullptr;
	int resolved = getaddrinfo(options_.address.c_str(), port.c_str(), &hints, &addresses);
	if (resolved != 0 || addresses == nullptr)
	{
		SetError("Не удалось разобрать адрес «" + options_.address + "»: " + SocketErrorMessage());
		return false;
	}

	tcp_socket_t listener = tcp_invalid_socket;
	for (addrinfo* item = addresses; item != nullptr; item = item->ai_next)
	{
		listener = socket(item->ai_family, item->ai_socktype, item->ai_protocol);
		if (listener == tcp_invalid_socket) continue;
		int reuse = 1;
		setsockopt(listener, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&reuse), sizeof(reuse));
		if (bind(listener, item->ai_addr, static_cast<tcp_socklen_t>(item->ai_addrlen)) == 0) break;
		tcp_close(listener);
		listener = tcp_invalid_socket;
	}
	freeaddrinfo(addresses);

	if (listener == tcp_invalid_socket)
	{
		SetError("Не удалось открыть " + options_.address + ":" + port + " (" + SocketErrorMessage() + ")");
		return false;
	}
	if (listen(listener, SOMAXCONN) != 0)
	{
		SetError("Не удалось начать прослушивание " + options_.address + ":" + port + " (" + SocketErrorMessage() + ")");
		tcp_close(listener);
		return false;
	}

	listenSocket_ = listener;
	ClearError();
	running_.store(true);
	acceptThread_ = std::thread(&TcpServer::AcceptLoop, this);
	return true;
}

void TcpServer::Stop()
{
	std::lock_guard<std::mutex> stopLock(stopMutex_);
	running_.store(false);

	// Потоки приёма выходят сами: select с таймаутом видит остановку, shutdown разбудит партнёра.
	DisconnectAll();
	if (acceptThread_.joinable()) acceptThread_.join();

	// Слушающий сокет закрывается только после остановки потока accept.
	tcp_socket_t listener = listenSocket_;
	listenSocket_ = tcp_invalid_socket;
	if (listener != tcp_invalid_socket) tcp_close(listener);

	std::unique_lock<std::mutex> lock(clientsMutex_);
	if (!clients_.empty())
	{
		clientsCv_.wait_for(lock, std::chrono::seconds(5), [this]() { return clients_.empty(); });
	}
}

void TcpServer::DisconnectAll()
{
	std::vector<std::pair<std::shared_ptr<Client>, tcp_socket_t>> snapshot;
	{
		std::lock_guard<std::mutex> lock(clientsMutex_);
		snapshot.reserve(clients_.size());
		for (const auto& item : clients_)
		{
			// Флаг закрытия читает поток приёма: сокет закрывает только владелец,
			// иначе номер хендла может быть переиспользован другим сокетом.
			item.second->closing.store(true);
			snapshot.push_back(std::make_pair(item.second, item.second->socket));
		}
	}
	for (const auto& item : snapshot)
	{
		if (item.second != tcp_invalid_socket) shutdown(item.second, tcp_shutdown_both);
	}
}

std::string TcpServer::LastError() const
{
	std::lock_guard<std::mutex> lock(errorMutex_);
	return lastError_;
}

void TcpServer::ClearError()
{
	std::lock_guard<std::mutex> lock(errorMutex_);
	lastError_.clear();
}

void TcpServer::SetError(const std::string& text)
{
	std::lock_guard<std::mutex> lock(errorMutex_);
	lastError_ = text;
}

void TcpServer::AcceptLoop()
{
	while (running_.load())
	{
		fd_set readSet;
		FD_ZERO(&readSet);
		FD_SET(listenSocket_, &readSet);
		// Таймаут нужен только чтобы заметить остановку сервера; на приём данных он не влияет.
		timeval timeout = { 0, 100000 };
		int ready = select(static_cast<int>(listenSocket_) + 1, &readSet, nullptr, nullptr, &timeout);
		if (!running_.load()) break;
		if (ready <= 0) continue;

		sockaddr_storage address = {};
		tcp_socklen_t addressLength = sizeof(address);
		tcp_socket_t accepted = accept(listenSocket_, reinterpret_cast<sockaddr*>(&address), &addressLength);
		if (accepted == tcp_invalid_socket) continue;

		std::shared_ptr<Client> client;
		{
			std::lock_guard<std::mutex> lock(clientsMutex_);
			if (static_cast<int>(clients_.size()) >= options_.maxClients)
			{
				SetError("Достигнут предел числа подключений (МаксимумКлиентов = " + std::to_string(options_.maxClients) + ")");
				tcp_close(accepted);
				continue;
			}
			client = std::make_shared<Client>();
			client->socket = accepted;
			client->id = ++nextClientId_;
			client->delimiter = options_.delimiter;
			client->encoding = options_.encoding;
			client->maxMessageSize = static_cast<size_t>(options_.maxMessageSize);
			client->buffer.resize(static_cast<size_t>(options_.bufferSize));
			client->eventSource = options_.eventSource;
			if (passClientId_.load()) client->eventSource += u":" + ToU16(client->id);			clients_[client->id] = client;
			clientCount_.store(static_cast<int>(clients_.size()));
		}
		++totalClients_;

		int noDelay = 1;
		setsockopt(accepted, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&noDelay), sizeof(noDelay));
		int receiveBuffer = options_.bufferSize * 4;
		setsockopt(accepted, SOL_SOCKET, SO_RCVBUF, reinterpret_cast<const char*>(&receiveBuffer), sizeof(receiveBuffer));

		std::thread(&TcpServer::ClientLoop, shared_from_this(), client).detach();
	}
}

void TcpServer::ClientLoop(std::shared_ptr<Client> client)
{
	while (running_.load() && !client->closing.load())
	{
		fd_set readSet;
		FD_ZERO(&readSet);
		FD_SET(client->socket, &readSet);
		// select просыпается сразу при появлении данных; таймаут нужен только для остановки.
		timeval timeout = { 0, 50000 };
		int ready = select(static_cast<int>(client->socket) + 1, &readSet, nullptr, nullptr, &timeout);
		if (!running_.load()) break;
		if (ready <= 0) continue;

		int received = recv(client->socket, client->buffer.data(), static_cast<int>(client->buffer.size()), 0);
		if (received <= 0) break;
		Process(client, client->buffer.data(), static_cast<size_t>(received));
	}
	RemoveClient(client);
}

void TcpServer::RemoveClient(const std::shared_ptr<Client>& client)
{
	tcp_socket_t socket = tcp_invalid_socket;
	{
		// Сокет объявляется недействительным под тем же мьютексом, что и карта клиентов,
		// и только после этого закрывается: номер хендла больше никто не увидит.
		std::lock_guard<std::mutex> lock(clientsMutex_);
		socket = client->socket;
		client->socket = tcp_invalid_socket;
		clients_.erase(client->id);
		clientCount_.store(static_cast<int>(clients_.size()));
	}
	clientsCv_.notify_all();
	if (socket != tcp_invalid_socket) tcp_close(socket);
}

void TcpServer::Process(const std::shared_ptr<Client>& client, const char* data, size_t size)
{
	if (size == 0) return;
	const std::string& delimiter = client->delimiter;

	if (delimiter.empty())
	{
		// «Сырой» режим: каждый прочитанный блок — отдельное событие.
		Deliver(client, data, size);
		return;
	}

	if (client->pending.empty())
	{
		const char* found = FindDelimiter(data, size, delimiter);
		size_t start = 0;
		while (found != nullptr)
		{
			size_t index = static_cast<size_t>(found - data);
			if (index > start) Deliver(client, data + start, index - start);
			start = index + delimiter.size();
			found = FindDelimiter(data + start, size - start, delimiter);
		}
		if (start < size) client->pending.assign(data + start, size - start);
	}
	else
	{
		size_t previousSize = client->pending.size();
		client->pending.append(data, size);
		// В уже накопленной части разделителя нет, поэтому искать имеет смысл
		// только с «стыка» (разделитель может быть разорван между пакетами).
		size_t scanFrom = previousSize >= delimiter.size() - 1 ? previousSize - (delimiter.size() - 1) : 0;
		const char* base = client->pending.data();
		size_t total = client->pending.size();

		const char* found = FindDelimiter(base + scanFrom, total - scanFrom, delimiter);
		if (found != nullptr)
		{
			size_t index = static_cast<size_t>(found - base);
			if (index > 0) Deliver(client, base, index);
			size_t start = index + delimiter.size();
			for (;;)
			{
				found = FindDelimiter(base + start, total - start, delimiter);
				if (found == nullptr) break;
				index = static_cast<size_t>(found - base);
				if (index > start) Deliver(client, base + start, index - start);
				start = index + delimiter.size();
			}
			if (start >= total) client->pending.clear();
			else client->pending.erase(0, start);
		}
	}

	// Защита от роста буфера, если разделитель в данных так и не появился.
	if (client->pending.size() >= client->maxMessageSize)
	{
		Deliver(client, client->pending.data(), client->pending.size());
		client->pending.clear();
	}
}

void TcpServer::Deliver(const std::shared_ptr<Client>& client, const char* data, size_t size)
{
	if (size == 0 || !sink_) return;
	BytesToUtf16(data, size, client->encoding, client->text);
	sink_->Emit(client->text, client->eventSource);
}
