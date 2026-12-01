#include "TcpServerComponent.h"

#include <cstdint>

std::vector<std::u16string> TcpServerComponent::names = {
	AddComponent(u"1C_TcpServer", []() { return new TcpServerComponent; }),
};

namespace
{
	/// Имя события, которое приходит в ВнешнееСобытие
	const char16_t* const kEventMessage = u"Data";

	inline WCHAR_T* PlatformString(const char16_t* text)
	{
		return reinterpret_cast<WCHAR_T*>(const_cast<char16_t*>(text));
	}

	inline WCHAR_T* PlatformString(const std::u16string& text)
	{
		return PlatformString(text.c_str());
	}

	std::u16string FromUtf8(const std::string& text)
	{
		std::u16string result;
		BytesToUtf16(text.data(), text.size(), TcpEncoding::Utf8, result);
		return result;
	}

	template <class Value>
	int64_t CheckRange(const Value& value, int64_t minimum, int64_t maximum, const char16_t* property, const char16_t* range)
	{
		int64_t number = static_cast<int64_t>(value);
		if (number < minimum || number > maximum)
		{
			throw std::u16string(u"Свойство «") + property + u"» должно быть в диапазоне " + range;
		}
		return number;
	}
}

void ConnectSink::Attach(IAddInDefBase* connection)
{
	std::lock_guard<std::mutex> lock(mutex_);
	connection_ = connection;
}

void ConnectSink::Detach()
{
	std::lock_guard<std::mutex> lock(mutex_);
	connection_ = nullptr;
}

void ConnectSink::Emit(const std::u16string& text, const std::u16string& source)
{
	std::lock_guard<std::mutex> lock(mutex_);
	// Вызов платформы удерживается под тем же мьютексом, что и Detach: после Done()
	// ни один поток приёма уже не обратится к платформе.
	if (connection_ != nullptr)
	{
		if (connection_->ExternalEvent(PlatformString(source), PlatformString(kEventMessage), PlatformString(text)))
		{
			return;
		}
	}
	PushLocked(text);
}

void ConnectSink::PushLocked(const std::u16string& text)
{
	if (queueDepth_ == 0)
	{
		++lost_;
		return;
	}
	while (!queue_.empty() && (queue_.size() >= queueDepth_ || queueBytes_ + text.size() > maxQueueBytes_))
	{
		queueBytes_ -= queue_.front().size();
		queue_.pop_front();
		++lost_;
	}
	queueBytes_ += text.size();
	queue_.push_back(text);
}

void ConnectSink::SetQueueDepth(int64_t depth)
{
	std::lock_guard<std::mutex> lock(mutex_);
	queueDepth_ = static_cast<size_t>(depth < 0 ? 0 : depth);
	while (queue_.size() > queueDepth_)
	{
		queueBytes_ -= queue_.front().size();
		queue_.pop_front();
		++lost_;
	}
}

bool ConnectSink::Take(std::u16string& text)
{
	std::lock_guard<std::mutex> lock(mutex_);
	if (queue_.empty()) return false;
	text = queue_.front();
	queueBytes_ -= queue_.front().size();
	queue_.pop_front();
	return true;
}

bool ConnectSink::HasData()
{
	std::lock_guard<std::mutex> lock(mutex_);
	return !queue_.empty();
}

int64_t ConnectSink::Size()
{
	std::lock_guard<std::mutex> lock(mutex_);
	return static_cast<int64_t>(queue_.size());
}

int64_t ConnectSink::Lost()
{
	std::lock_guard<std::mutex> lock(mutex_);
	return lost_;
}

void ConnectSink::Clear()
{
	std::lock_guard<std::mutex> lock(mutex_);
	queue_.clear();
	queueBytes_ = 0;
}

TcpServerComponent::TcpServerComponent()
{
	sink_ = std::make_shared<ConnectSink>();

	AddProperty(u"Address", u"Адрес",
		[&](VH value) { value = address_; },
		[&](VH value) { SetAddress(value); });

	AddProperty(u"Port", u"Порт",
		[&](VH value) { value = port_; },
		[&](VH value) { SetPort(value); });

	AddProperty(u"Encoding", u"Кодировка",
		[&](VH value) { value = encodingName_; },
		[&](VH value) { SetEncodingValue(value); });

	AddProperty(u"Delimiter", u"Разделитель",
		[&](VH value) { value = delimiter_; },
		[&](VH value) { SetDelimiter(value); });

	AddProperty(u"MaxClients", u"МаксимумКлиентов",
		[&](VH value) { value = maxClients_; },
		[&](VH value) { SetMaxClients(value); });

	AddProperty(u"BufferSize", u"РазмерБуфера",
		[&](VH value) { value = bufferSize_; },
		[&](VH value) { SetBufferSize(value); });

	AddProperty(u"MaxMessageSize", u"МаксимумСообщения",
		[&](VH value) { value = maxMessageSize_; },
		[&](VH value) { SetMaxMessageSize(value); });

	AddProperty(u"QueueDepth", u"ГлубинаОчереди",
		[&](VH value) { value = queueDepth_; },
		[&](VH value) { SetQueueDepthValue(value); });

	AddProperty(u"EventBufferDepth", u"ГлубинаБуфераСобытий",
		[&](VH value) { value = eventBufferDepth_; },
		[&](VH value) { SetEventBufferDepth(value); });

	AddProperty(u"PassClientId", u"ПередаватьИдКлиента",
		[&](VH value) { value = passClientId_; },
		[&](VH value) { SetPassClientId(value); });

	AddProperty(u"IsRunning", u"Активен",
		[&](VH value) { value = server_ != nullptr && server_->IsRunning(); });

	AddProperty(u"Clients", u"Клиентов",
		[&](VH value) { value = static_cast<int64_t>(server_ != nullptr ? server_->ClientCount() : 0); });

	AddProperty(u"TotalClients", u"ВсегоСоединений",
		[&](VH value) { value = server_ != nullptr ? server_->TotalClients() : 0; });

	AddProperty(u"QueueSize", u"ЗаписейВОчереди",
		[&](VH value) { value = sink_->Size(); });

	AddProperty(u"Lost", u"Потеряно",
		[&](VH value) { value = sink_->Lost(); });

	AddProperty(u"LastError", u"ПоследняяОшибка",
		[&](VH value) { value = server_ != nullptr ? FromUtf8(server_->LastError()) : u""; });

	AddFunction(u"Start", u"Запустить",
		[&]() { this->result = this->StartServer(); });

	AddProcedure(u"Stop", u"Остановить",
		[&]() { this->StopServer(); });

	AddFunction(u"GetData", u"ПолучитьДанные",
		[&]()
		{
			std::u16string text;
			this->result = sink_->Take(text) ? text : std::u16string();
		});

	AddFunction(u"HasData", u"ЕстьДанные",
		[&]() { this->result = sink_->HasData(); });

	AddProcedure(u"ClearQueue", u"ОчиститьОчередь",
		[&]() { sink_->Clear(); });

	AddProcedure(u"DisconnectClients", u"ОтключитьКлиентов",
		[&]() { if (server_ != nullptr) server_->DisconnectAll(); });
}

TcpServerComponent::~TcpServerComponent()
{
	sink_->Detach();
	if (server_ != nullptr)
	{
		server_->Stop();
		server_.reset();
	}
}

void TcpServerComponent::OnInit()
{
	IAddInDefBase* connection = Connection();
	sink_->Attach(connection);
	if (connection != nullptr)
	{
		connection->SetEventBufferDepth(static_cast<long>(eventBufferDepth_));
	}
}

void TcpServerComponent::OnDone()
{
	// После Detach() потоки приёма не обращаются к платформе, поэтому порядок важен.
	sink_->Detach();
	if (server_ != nullptr) server_->Stop();
}

void TcpServerComponent::RequireStopped() const
{
	if (server_ != nullptr && server_->IsRunning())
	{
		throw std::u16string(u"Сначала остановите сервер (метод Остановить)");
	}
}

void TcpServerComponent::RefreshDelimiter()
{
	delimiterBytes_ = Utf16ToBytes(delimiter_, encoding_);
}

void TcpServerComponent::RaiseError(const std::u16string& text)
{
	AddError(text);
}

bool TcpServerComponent::StartServer()
{
	if (!server_) server_ = std::make_shared<TcpServer>(sink_);

	TcpServer::Options options;
	options.address = Utf16ToBytes(address_, TcpEncoding::Utf8);
	options.port = static_cast<int>(port_);
	options.delimiter = delimiterBytes_;
	options.encoding = encoding_;
	options.maxClients = static_cast<int>(maxClients_);
	options.bufferSize = static_cast<int>(bufferSize_);
	options.maxMessageSize = static_cast<int>(maxMessageSize_);
	options.passClientId = passClientId_;
	options.eventSource = u"1C_TcpServer";

	if (server_->Start(std::move(options))) return true;

	RaiseError(FromUtf8(server_->LastError()));
	return false;
}

void TcpServerComponent::StopServer()
{
	if (server_ != nullptr) server_->Stop();
}

void TcpServerComponent::SetAddress(VH value)
{
	RequireStopped();
	std::u16string address = static_cast<std::u16string>(value);
	address_ = address.empty() ? std::u16string(u"0.0.0.0") : address;
}

void TcpServerComponent::SetPort(VH value)
{
	RequireStopped();
	port_ = CheckRange(value, 0, 65535, u"Порт", u"0..65535");
}

void TcpServerComponent::SetEncodingValue(VH value)
{
	RequireStopped();
	std::u16string name = static_cast<std::u16string>(value);
	TcpEncoding encoding = TcpEncoding::Utf8;
	if (!ParseTcpEncoding(name, encoding))
	{
		throw std::u16string(u"Неизвестная кодировка «") + name + u"». Допустимо: UTF-8, CP1251, BASE64";
	}
	encoding_ = encoding;
	encodingName_ = TcpEncodingName(encoding);
	RefreshDelimiter();
}

void TcpServerComponent::SetDelimiter(VH value)
{
	RequireStopped();
	delimiter_ = static_cast<std::u16string>(value);
	RefreshDelimiter();
}

void TcpServerComponent::SetMaxClients(VH value)
{
	RequireStopped();
	maxClients_ = CheckRange(value, 1, 10000, u"МаксимумКлиентов", u"1..10000");
}

void TcpServerComponent::SetBufferSize(VH value)
{
	RequireStopped();
	bufferSize_ = CheckRange(value, 1024, 16 * 1024 * 1024, u"РазмерБуфера", u"1024..16777216");
}

void TcpServerComponent::SetMaxMessageSize(VH value)
{
	RequireStopped();
	maxMessageSize_ = CheckRange(value, 1024, 64 * 1024 * 1024, u"МаксимумСообщения", u"1024..67108864");
}

void TcpServerComponent::SetQueueDepthValue(VH value)
{
	queueDepth_ = CheckRange(value, 0, 1000000, u"ГлубинаОчереди", u"0..1000000");
	sink_->SetQueueDepth(queueDepth_);
}

void TcpServerComponent::SetEventBufferDepth(VH value)
{
	eventBufferDepth_ = CheckRange(value, 1, 1000000, u"ГлубинаБуфераСобытий", u"1..1000000");
	IAddInDefBase* connection = Connection();
	if (connection != nullptr) connection->SetEventBufferDepth(static_cast<long>(eventBufferDepth_));
}

void TcpServerComponent::SetPassClientId(VH value)
{
	passClientId_ = static_cast<bool>(value);
	if (server_ != nullptr) server_->SetPassClientId(passClientId_);
}
