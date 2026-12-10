#pragma once

namespace engine {

class EngineContext;

class App {
public:
	explicit App(EngineContext* context);
	~App();

	void Tick() const;
	void PostTick() const;

	// Whether the main loop should end (window::QuitRequest). Read it after PostTick.
	[[nodiscard]] bool QuitRequested() const;

private:
	EngineContext* context_;
};

} // namespace engine
