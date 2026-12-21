#pragma once

// The object whose own update the calling thread runs now. The engine updates each actor in a job of its own, on a job
// thread (docs/DESIGN.md, "Which thread a hook runs on"): our hook of that update may write that actor there, and no
// other. A scope inside another (an update that runs another's) gives the first back at its end. No game here, so it is
// unit-tested; MainThread::MayWrite asks it.
class OwnUpdate
{
public:
	explicit OwnUpdate(const void* a_object) :
		before(current)
	{
		current = a_object;
	}
	~OwnUpdate() { current = before; }

	OwnUpdate(const OwnUpdate&) = delete;
	OwnUpdate& operator=(const OwnUpdate&) = delete;

	[[nodiscard]] static bool Of(const void* a_object) { return a_object && current == a_object; }

private:
	const void*                            before;
	static inline thread_local const void* current = nullptr;
};
