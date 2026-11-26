// Claude (2026-11-18): замена vstgui/lib/platform/win32/win32taskexecutor.cpp для сборки MinGW-w64.
// ЧТО ДЕЛАЕТ: тот же класс Win32TaskExecutor (очереди задач VSTGUI): главная очередь — через скрытое окно
//   сообщений, как в оригинале; фоновая — отдельный поток на задачу; последовательные (serial) очереди —
//   свой поток, задачи строго по порядку.
// ПОЧЕМУ: оригинал построен на ppltasks.h (Concurrency Runtime из MSVC) — в MinGW её нет.
// ЧТО ОТКЛОНИЛИ: править файл в самом SDK (скачивается заново при каждой чистой сборке);
//   пул потоков Windows (TrySubmitThreadpoolCallback) — проще и прозрачнее на std::thread, нагрузка мизерная
//   (плагин TS-10 очередями VSTGUI почти не пользуется).
// Исходный файл: часть VSTGUI, лицензия BSD (github.com/steinbergmedia/vstgui/LICENSE).

#include "vstgui/lib/platform/win32/win32taskexecutor.h"
#include "vstgui/lib/vstguidebug.h"
#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace VSTGUI {
namespace Detail {

struct Queue
{
	Queue (uint64_t id) : queueID ({id}) {}
	virtual ~Queue () noexcept = default;
	virtual void schedule (Tasks::Task&& task) const = 0;
	bool empty () const { return numTasks == 0u; }
	mutable std::atomic<uint32_t> numTasks {0u};
	mutable Tasks::Queue queueID;
};

// главная очередь: задача уходит сообщением в скрытое окно и выполняется в потоке окна (как в оригинале)
struct MainQueue final : Queue
{
	static constexpr UINT WM_USER_ASYNC = WM_USER;
	MainQueue (HINSTANCE inst) : Queue (0u), instance (inst)
	{
		std::wstring cls = L"VSTGUI Tasks MessageWindow ";
		cls += std::to_wstring (reinterpret_cast<uint64_t> (this));
		WNDCLASSEXW wcex {};
		wcex.cbSize = sizeof (wcex);
		wcex.lpfnWndProc = WndMessageProc;
		wcex.hInstance = instance;
		wcex.lpszClassName = cls.c_str ();
		atom = RegisterClassExW (&wcex);
		window = CreateWindowExW (0, cls.c_str (), nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, instance, nullptr);
		SetWindowLongPtrW (window, GWLP_USERDATA, reinterpret_cast<LONG_PTR> (this));
	}
	~MainQueue () noexcept override
	{
		if (window)
		{
			while (numTasks > 0u && handleNextTask ()) {}
			DestroyWindow (window);
			UnregisterClassW (MAKEINTATOM (atom), instance);
		}
	}
	static LRESULT CALLBACK WndMessageProc (HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
	{
		auto self = reinterpret_cast<MainQueue*> (GetWindowLongPtrW (hwnd, GWLP_USERDATA));
		if (self && hwnd == self->window && msg == WM_USER_ASYNC)
		{
			auto* task = reinterpret_cast<Tasks::Task*> (wParam);
			(*task) ();
			delete task;
			self->numTasks--;
			return 0;
		}
		return DefWindowProcW (hwnd, msg, wParam, lParam);
	}
	void schedule (Tasks::Task&& t) const override
	{
		numTasks++;
		auto task = new Tasks::Task (std::move (t));
		if (!PostMessageW (window, WM_USER_ASYNC, reinterpret_cast<WPARAM> (task), 0))
		{
			delete task;
			numTasks--;
		}
	}
	bool handleNextTask ()
	{
		MSG msg {};
		if (PeekMessageW (&msg, window, 0, 0, PM_REMOVE))
		{
			TranslateMessage (&msg);
			DispatchMessageW (&msg);
			return true;
		}
		return false;
	}
	ATOM atom {};
	HINSTANCE instance {nullptr};
	HWND window {nullptr};
};

// фоновая очередь: каждая задача — в своём отсоединённом потоке
struct BackgroundQueue final : Queue
{
	BackgroundQueue () : Queue (1u) {}
	void schedule (Tasks::Task&& task) const override
	{
		numTasks++;
		std::thread ([this, t = std::move (task)] () {
			t ();
			numTasks--;
		}).detach ();
	}
};

// последовательная очередь: один рабочий поток, задачи по порядку; поток живёт, пока есть задачи
struct SerialQueue final : Queue, std::enable_shared_from_this<SerialQueue>
{
	SerialQueue (const char* n, uint64_t id) : Queue (id) { if (n) name = n; }
	void schedule (Tasks::Task&& task) const override
	{
		numTasks++;
		std::lock_guard<std::mutex> g (mx);
		pending.push_back (std::move (task));
		if (running)
			return;
		running = true;
		std::thread ([self = shared_from_this ()] () { self->drain (); }).detach ();
	}
	void drain () const
	{
		for (;;)
		{
			Tasks::Task t;
			{
				std::lock_guard<std::mutex> g (mx);
				if (pending.empty ())
				{
					running = false;
					return;
				}
				t = std::move (pending.front ());
				pending.pop_front ();
			}
			t ();
			numTasks--;
		}
	}
	std::string name;
	mutable std::mutex mx;
	mutable std::deque<Tasks::Task> pending;
	mutable bool running {false};
};

} // Detail

struct Win32TaskExecutor::Impl
{
	std::unique_ptr<Detail::MainQueue> mainQueue;
	Detail::BackgroundQueue backgroundQueue;
	std::vector<std::shared_ptr<Detail::SerialQueue>> serialQueues;
	std::mutex serialQueueLock;
	std::thread::id mainThreadId {std::this_thread::get_id ()};
	uint64_t nextSerialQueueID {2u};

	const Detail::Queue* queueFromQueueID (const Tasks::Queue& q)
	{
		if (q.identifier == mainQueue->queueID.identifier)
			return mainQueue.get ();
		if (q.identifier == backgroundQueue.queueID.identifier)
			return &backgroundQueue;
		std::lock_guard<std::mutex> g (serialQueueLock);
		auto it = std::find_if (serialQueues.begin (), serialQueues.end (),
								[&] (const auto& el) { return el->queueID.identifier == q.identifier; });
		return it != serialQueues.end () ? it->get () : nullptr;
	}
};

Win32TaskExecutor::Win32TaskExecutor (HINSTANCE instance)
{
	impl = std::make_unique<Impl> ();
	init (instance);
}

Win32TaskExecutor::~Win32TaskExecutor () noexcept
{
	while (!impl->backgroundQueue.empty ())
		std::this_thread::sleep_for (std::chrono::milliseconds (1));
}

void Win32TaskExecutor::init (HINSTANCE instance) { impl->mainQueue = std::make_unique<Detail::MainQueue> (instance); }

const Tasks::Queue& Win32TaskExecutor::getMainQueue () const { return impl->mainQueue->queueID; }
const Tasks::Queue& Win32TaskExecutor::getBackgroundQueue () const { return impl->backgroundQueue.queueID; }

Tasks::Queue Win32TaskExecutor::makeSerialQueue (const char* name) const
{
	std::lock_guard<std::mutex> g (impl->serialQueueLock);
	auto q = std::make_shared<Detail::SerialQueue> (name, impl->nextSerialQueueID++);
	impl->serialQueues.emplace_back (q);
	return q->queueID;
}

void Win32TaskExecutor::releaseSerialQueue (const Tasks::Queue& queue) const
{
	std::shared_ptr<Detail::SerialQueue> q;
	{
		std::lock_guard<std::mutex> g (impl->serialQueueLock);
		auto it = std::find_if (impl->serialQueues.begin (), impl->serialQueues.end (),
								[&] (const auto& el) { return el->queueID.identifier == queue.identifier; });
		if (it == impl->serialQueues.end ())
			return;
		q = std::move (*it);
		impl->serialQueues.erase (it);
	}
	while (q->numTasks > 0u)
		std::this_thread::sleep_for (std::chrono::milliseconds (1));
}

void Win32TaskExecutor::schedule (const Tasks::Queue& queue, Tasks::Task&& task) const
{
	if (auto q = impl->queueFromQueueID (queue))
		q->schedule (std::move (task));
}

void Win32TaskExecutor::waitAllTasksExecuted (const Tasks::Queue& queue) const
{
	if (auto q = impl->queueFromQueueID (queue))
		while (q->numTasks > 0u)
			if (!impl->mainQueue->handleNextTask ())
				std::this_thread::sleep_for (std::chrono::milliseconds (1));
}

void Win32TaskExecutor::waitAllTasksExecuted () const
{
	waitAllTasksExecuted (getBackgroundQueue ());
	waitAllTasksExecuted (getMainQueue ());
}

} // VSTGUI
