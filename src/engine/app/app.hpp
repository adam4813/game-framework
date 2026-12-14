#pragma once

namespace engine {

class EngineContext;

class App {
public:
	explicit App(EngineContext* context);
	~App();

	// One Frame: PollFrame, then RunFrame. What a Game uses unless it has work of its own between the two.
	void Tick() const;
	// The first half of a Frame: polls the window, which fills the InputSample and window::FrameClock. A Game that
	// steps something of its own (a second world) reads this Frame's FrameClock::dt after this call.
	void PollFrame() const;
	// The second half: runs the world on the polled input and dt, draws and presents. Call it once after each
	// PollFrame; without one it reruns on the last Frame's input and dt.
	void RunFrame() const;
	void PostTick() const;

	// Whether the main loop should end (window::QuitRequest). Read it after PostTick.
	[[nodiscard]] bool QuitRequested() const;

private:
	EngineContext* context_;
};

} // namespace engine
