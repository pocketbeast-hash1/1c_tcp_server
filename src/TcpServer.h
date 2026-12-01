#ifndef __TCPSERVER_H__
#define __TCPSERVER_H__

// Заголовки сокетов должны подключаться раньше windows.h (см. stdafx.h),
// иначе winsock.h и winsock2.h конфликтуют.
#ifdef _WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#if defined(_MSC_VER)
#pragma comment(lib, "ws2_32.lib")
#endif
#else
#include <arpa/inet.h>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/select.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>
#endif

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WINDOWS
using tcp_socket_t = SOCKET;
using tcp_socklen_t = int;
static const tcp_socket_t tcp_invalid_socket = INVALID_SOCKET;
static const int tcp_shutdown_both = SD_BOTH;
#else
using tcp_socket_t = int;
using tcp_socklen_t = socklen_t;
static const tcp_socket_t tcp_invalid_socket = -1;
static const int tcp_shutdown_both = SHUT_RDWR;
#endif

inline void tcp_close(tcp_socket_t socket)
{
#ifdef _WINDOWS
	closesocket(socket);
#else
	::close(socket);
#endif
}

/// Кодировка, в которой байты сокета превращаются в строку для 1С.
enum class TcpEncoding
{
	Utf8 = 0,
	Cp1251 = 1,
	Base64 = 2
};

/// Разбор имени кодировки: UTF-8/UTF8, CP1251/ANSI/WINDOWS-1251, BASE64/B64.
bool ParseTcpEncoding(const std::u16string& name, TcpEncoding& value);
const char16_t* TcpEncodingName(TcpEncoding value);

/// Байты сокета -> строка для 1С. out переиспользуется вызывающим кодом (без лишних аллокаций).
void BytesToUtf16(const char* data, size_t size, TcpEncoding encoding, std::u16string& out);
/// Строка 1С -> байты (нужно для свойства «Разделитель»).
std::string Utf16ToBytes(const std::u16string& text, TcpEncoding encoding);

/// Приёмник принятых данных. Реализуется компонентой 1С (внешнее событие + очередь).
class IDataSink
{
public:
	virtual ~IDataSink() {}
	/// text - данные, source - источник внешнего события (уже с идентификатором клиента, если он нужен).
	virtual void Emit(const std::u16string& text, const std::u16string& source) = 0;
};

/// TCP-сервер: слушающий сокет + поток приёма на каждое соединение.
class TcpServer : public std::enable_shared_from_this<TcpServer>
{
public:
	struct Options
	{
		std::string address = "0.0.0.0";
		int port = 0;
		/// Пустая строка - «сырой» режим: одно событие на один recv.
		std::string delimiter = "\n";
		TcpEncoding encoding = TcpEncoding::Utf8;
		int maxClients = 64;
		int bufferSize = 64 * 1024;
		int maxMessageSize = 1024 * 1024;
		bool passClientId = false;
		std::u16string eventSource = u"1C_TcpServer";
	};

	explicit TcpServer(std::shared_ptr<IDataSink> sink);
	~TcpServer();

	/// false - запустить не удалось, текст ошибки в LastError().
	bool Start(Options options);
	/// Остановка: закрывает сокеты и дожидается потоков приёма.
	void Stop();
	/// Отключает всех подключённых клиентов, не останавливая сервер.
	void DisconnectAll();
	/// Добавлять номер клиента в источник события (действует на новые подключения).
	void SetPassClientId(bool value) { passClientId_.store(value); }

	bool IsRunning() const { return running_.load(); }
	int ClientCount() const { return clientCount_.load(); }
	int64_t TotalClients() const { return totalClients_.load(); }
	std::string LastError() const;
	void ClearError();

private:
	struct Client;

	void AcceptLoop();
	void ClientLoop(std::shared_ptr<Client> client);
	void Process(const std::shared_ptr<Client>& client, const char* data, size_t size);
	void Deliver(const std::shared_ptr<Client>& client, const char* data, size_t size);
	void RemoveClient(const std::shared_ptr<Client>& client);
	void SetError(const std::string& text);

	std::shared_ptr<IDataSink> sink_;
	Options options_;
	std::atomic<bool> running_{ false };
	std::atomic<int> clientCount_{ 0 };
	std::atomic<int64_t> totalClients_{ 0 };
	std::atomic<uint64_t> nextClientId_{ 0 };
	std::atomic<bool> passClientId_{ false };
	mutable std::mutex errorMutex_;
	std::string lastError_;
	tcp_socket_t listenSocket_ = tcp_invalid_socket;
	std::thread acceptThread_;
	std::mutex clientsMutex_;
	std::condition_variable clientsCv_;
	std::map<uint64_t, std::shared_ptr<Client>> clients_;
	std::mutex stopMutex_;
};

#endif //__TCPSERVER_H__
