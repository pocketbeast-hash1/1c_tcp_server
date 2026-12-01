#ifndef __TCPSERVERCOMPONENT_H__
#define __TCPSERVERCOMPONENT_H__

#include "TcpServer.h"

#include <deque>
#include <mutex>

#include "AddInNative.h"

/// Доставка принятых данных в 1С: внешнее событие, а если платформа его не приняла - очередь.
class ConnectSink : public IDataSink
{
public:
	void Attach(IAddInDefBase* connection);
	void Detach();
	void Emit(const std::u16string& text, const std::u16string& source) override;

	void SetQueueDepth(int64_t depth);
	bool Take(std::u16string& text);
	bool HasData();
	int64_t Size();
	int64_t Lost();
	void Clear();

private:
	void PushLocked(const std::u16string& text);

	std::mutex mutex_;
	IAddInDefBase* connection_ = nullptr;
	std::deque<std::u16string> queue_;
	size_t queueBytes_ = 0;
	size_t queueDepth_ = 10000;
	size_t maxQueueBytes_ = 8 * 1024 * 1024;
	int64_t lost_ = 0;
};

class TcpServerComponent : public AddInNative
{
public:
	TcpServerComponent();
	~TcpServerComponent() override;

protected:
	void OnInit() override;
	void OnDone() override;

private:
	static std::vector<std::u16string> names;

	void SetAddress(VH value);
	void SetPort(VH value);
	void SetEncodingValue(VH value);
	void SetDelimiter(VH value);
	void SetMaxClients(VH value);
	void SetBufferSize(VH value);
	void SetMaxMessageSize(VH value);
	void SetQueueDepthValue(VH value);
	void SetEventBufferDepth(VH value);
	void SetPassClientId(VH value);

	void RequireStopped() const;
	void RefreshDelimiter();
	bool StartServer();
	void StopServer();
	void RaiseError(const std::u16string& text);

	std::shared_ptr<ConnectSink> sink_;
	std::shared_ptr<TcpServer> server_;

	std::u16string address_ = u"0.0.0.0";
	int64_t port_ = 0;
	TcpEncoding encoding_ = TcpEncoding::Utf8;
	std::u16string encodingName_ = u"UTF-8";
	std::u16string delimiter_ = u"\n";
	std::string delimiterBytes_ = "\n";
	int64_t maxClients_ = 64;
	int64_t bufferSize_ = 64 * 1024;
	int64_t maxMessageSize_ = 1024 * 1024;
	int64_t queueDepth_ = 10000;
	int64_t eventBufferDepth_ = 10000;
	bool passClientId_ = false;
};

#endif //__TCPSERVERCOMPONENT_H__
