// SPDX-License-Identifier: BSD-2-Clause
// Copyright (c) 2026, The KaOS Authors
//
// Scripts within one team (LLD-04.5 §8), on the host's threads.
#include "../../../system/kits/app/looper/core.hpp"

#include <AppDefs.h>
#include <Application.h>
#include <Looper.h>
#include <PropertyInfo.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <functional>
#include <kaos/ktest/ktest.hpp>
#include <random>
#include <string>
#include <thread>
#include <vector>

using namespace BPrivate;

namespace {

constexpr uint32 kCommands[] = {B_GET_PROPERTY,    B_SET_PROPERTY,     B_CREATE_PROPERTY,
                                B_DELETE_PROPERTY, B_COUNT_PROPERTIES, B_EXECUTE_PROPERTY};

// A program: an application, and a looper with two handlers of its own.
class Program
{
  public:
	Program()
	{
		std::atomic<bool> ready = false;
		thread_ = std::thread([&] {
			app_ = new BApplication("application/x-vnd.kaos-script-test");
			app_messenger = BMessenger(app_);
			ready = true;
			app_->Unlock();
			(void)app_->Lock();
			(void)app_->Run();
			delete app_;
		});
		while (!ready) {
			std::this_thread::yield();
		}
	}
	~Program()
	{
		(void)app_messenger.SendMessage(B_QUIT_REQUESTED);
		thread_.join();
	}
	Program(const Program&) = delete;
	Program& operator=(const Program&) = delete;

	BMessenger app_messenger;

  private:
	std::thread thread_;
	BApplication* app_ = nullptr;
};

// Answers "Colour", and says which thread did it.
class Painted : public BHandler
{
  public:
	explicit Painted(const char* name) : BHandler(name) {}
	BHandler* ResolveSpecifier(BMessage* message, int32 index, BMessage* specifier, int32 form,
	                           const char* property) override
	{
		return BPropertyInfo(kTable).FindMatch(message, index, specifier, form, property) >= 0
		           ? this
				   : BHandler::ResolveSpecifier(message, index, specifier, form, property);
	}
	status_t GetSupportedSuites(BMessage* data) override
	{
		const BPropertyInfo info(kTable);
		(void)data->AddString("suites", "suite/x-vnd.kaos-painted");
		(void)data->AddFlat("messages", &info);
		return BHandler::GetSupportedSuites(data);
	}
	void MessageReceived(BMessage* message) override
	{
		BMessage specifier;
		const char* property = nullptr;
		int32 form = 0;
		int32 index = 0;
		if (message->GetCurrentSpecifier(&index, &specifier, &form, &property) != B_OK ||
		    std::strcmp(property, "Colour") != 0) {
			BHandler::MessageReceived(message);
			return;
		}
		BMessage reply(B_REPLY);
		if (message->what == B_SET_PROPERTY) {
			const char* to = nullptr;
			const status_t status = message->FindString("data", &to);
			if (status == B_OK) {
				colour_ = to;
			}
			(void)reply.AddInt32("error", status);
		} else {
			(void)reply.AddString("result", colour_.c_str());
			(void)reply.AddInt64("thread", find_thread(nullptr));
		}
		(void)message->SendReply(&reply);
	}

	// As programs for BeOS write them.
	static inline property_info kTable[] = {{"Colour",
	                                         {B_GET_PROPERTY, B_SET_PROPERTY, 0},
	                                         {B_DIRECT_SPECIFIER, 0},
	                                         "what it is painted in",
	                                         7,
	                                         {B_STRING_TYPE}},
	                                        {}};

  private:
	std::string colour_ = "grey";
};

struct Wall { // a looper with two handlers
	Wall() : looper(new BLooper("wall"))
	{
		looper->AddHandler(new Painted("left"));
		looper->AddHandler(new Painted("right"));
		messenger = BMessenger(looper);
		thread = looper->Run();
	}
	~Wall()
	{
		if (looper->Lock()) {
			for (BHandler* const h : {looper->HandlerAt(1), looper->HandlerAt(2)}) {
				delete h;
			}
			looper->Quit();
		}
	}
	Wall(const Wall&) = delete;
	Wall& operator=(const Wall&) = delete;
	BLooper* looper;
	BMessenger messenger;
	thread_id thread = 0;
};

struct Answer {
	status_t sent = B_ERROR;
	BMessage reply;
	bool ok() const { return sent == B_OK && reply.what == B_REPLY && error() == B_OK; }
	bool refused(status_t with) const
	{
		return sent == B_OK && reply.what == B_MESSAGE_NOT_UNDERSTOOD && error() == with &&
		       reply.HasString("message");
	}
	status_t error() const { return reply.GetInt32("error", B_OK); }
	std::string text() const { return reply.GetString("result", "<none>"); }
	int32 number() const { return reply.GetInt32("result", -1); }
};
Answer ask(const BMessenger& to, BMessage& message)
{
	Answer a;
	a.sent = to.SendMessage(&message, &a.reply, 10'000'000, 10'000'000);
	return a;
}
// Each `how` adds a specifier.
template <class... How> Answer ask(const BMessenger& to, uint32 what, How&&... how)
{
	BMessage m(what);
	(how(m), ...);
	return ask(to, m);
}
auto direct(const char* property)
{
	return [=](BMessage& m) { (void)m.AddSpecifier(property); };
}
template <class V> auto item(const char* property, V v)
{
	return [=](BMessage& m) { (void)m.AddSpecifier(property, v); };
}
auto other(uint32 form, const char* property, int32 index)
{
	return [=](BMessage& m) {
		BMessage specifier(form);
		(void)specifier.AddString("property", property);
		(void)specifier.AddInt32("index", index);
		(void)specifier.AddInt32("id", index);
		(void)specifier.AddInt32("range", 1);
		(void)specifier.AddString("name", "wall");
		(void)m.AddSpecifier(&specifier);
	};
}

} // namespace

KTEST_CASE(script, syntax)
{
	BMessage m(B_GET_PROPERTY);
	CHECK(!m.HasSpecifiers() && m.SetCurrentSpecifier(0) == B_BAD_INDEX);
	CHECK(m.AddSpecifier("Text", 3, -1) == B_BAD_VALUE && !m.HasSpecifiers());
	CHECK(m.AddSpecifier(static_cast<const char*>(nullptr)) == B_BAD_VALUE);
	CHECK(m.AddSpecifier("Text", 3, 4) == B_OK && m.AddSpecifier("View", "text") == B_OK &&
	      m.AddSpecifier("Window", 0) == B_OK && m.AddSpecifier("Direct") == B_OK);
	int32 index = 0;
	CHECK(m.HasSpecifiers() && m.GetCurrentSpecifier(&index) == B_BAD_SCRIPT_SYNTAX &&
	      m.PopSpecifier() == B_BAD_VALUE);
	const uint32 forms[] = {B_RANGE_SPECIFIER, B_NAME_SPECIFIER, B_INDEX_SPECIFIER,
	                        B_DIRECT_SPECIFIER};
	const char* const names[] = {"Text", "View", "Window", "Direct"};
	(void)make_delivery(m);
	const BMessage copy(m); // says the same
	for (int32 i = 3; i >= 0; i--) {
		BMessage specifier;
		int32 form = 0;
		const char* property = nullptr;
		CHECK(m.GetCurrentSpecifier(&index, &specifier, &form, &property) == B_OK && index == i);
		CHECK(uint32(form) == forms[i] && std::strcmp(property, names[i]) == 0);
		CHECK(m.PopSpecifier() == B_OK);
	}
	CHECK(m.GetCurrentSpecifier(&index) == B_BAD_SCRIPT_SYNTAX && m.PopSpecifier() == B_BAD_VALUE);
	CHECK(copy.GetCurrentSpecifier(&index) == B_OK && index == 3);
	CHECK(m.SetCurrentSpecifier(4) == B_BAD_INDEX && m.SetCurrentSpecifier(1) == B_OK &&
	      m.GetCurrentSpecifier(&index) == B_OK && index == 1);
}

// Every row of the suites that there are, with every command and every form.
KTEST_CASE(script, resolve)
{
	const Program program;
	const Wall wall;
	const BMessenger& app = program.app_messenger;
	BMessenger left;
	CHECK(ask(wall.messenger, B_GET_PROPERTY, item("Handler", 1))
	          .reply.FindMessenger("result", &left) == B_OK);
	CHECK(left.IsValid() && left != wall.messenger);
	struct Row {
		const BMessenger& of;
		const char* property;
		uint32 command; // 0: the thing that it names answers
		std::vector<uint32> forms;
	};
	const std::vector<Row> rows = {
	    {left, "Suites", B_GET_PROPERTY, {B_DIRECT_SPECIFIER}},
	    {left, "Messenger", B_GET_PROPERTY, {B_DIRECT_SPECIFIER}},
	    {left, "InternalName", B_GET_PROPERTY, {B_DIRECT_SPECIFIER}},
	    {wall.messenger, "InternalName", B_GET_PROPERTY, {B_DIRECT_SPECIFIER}},
	    {wall.messenger, "Handler", 0, {B_INDEX_SPECIFIER, B_REVERSE_INDEX_SPECIFIER}},
	    {wall.messenger, "Handler", B_COUNT_PROPERTIES, {B_DIRECT_SPECIFIER}},
	    {wall.messenger, "Handlers", B_GET_PROPERTY, {B_DIRECT_SPECIFIER}},
	    {app,
		 "Looper",
		 0,
		 {B_INDEX_SPECIFIER, B_REVERSE_INDEX_SPECIFIER, B_NAME_SPECIFIER, B_ID_SPECIFIER}},
	    {app, "Looper", B_COUNT_PROPERTIES, {B_DIRECT_SPECIFIER}},
	    {app, "Loopers", B_GET_PROPERTY, {B_DIRECT_SPECIFIER}},
	    {app, "Name", B_GET_PROPERTY, {B_DIRECT_SPECIFIER}}};
	BMessenger last;
	const auto wall_id =
	    int32(token_of(*wall.looper)); // of the four forms the id is what only this one has
	for (const Row& row : rows) {
		for (const uint32 what : kCommands) {
			for (uint32 form = B_DIRECT_SPECIFIER; form <= B_ID_SPECIFIER; form++) {
				bool right = false;
				for (const Row& r : rows) { // a property may have two rows
					right = right ||
					        (&r.of == &row.of && std::strcmp(r.property, row.property) == 0 &&
					         (r.command == what || (r.command == 0 && what == B_GET_PROPERTY)) &&
					         std::ranges::find(r.forms, form) != r.forms.end());
				}
				const Answer a = ask(
				    row.of, what, other(form, row.property, form == B_ID_SPECIFIER ? wall_id : 1));
				if (a.sent != B_OK || a.ok() != right ||
				    (!right && a.reply.what != B_MESSAGE_NOT_UNDERSTOOD)) {
					static char text[160];
					(void)std::snprintf(text, sizeof text, "%s, command %x, form %u: %x, error %x",
					                    row.property, unsigned(what), unsigned(form),
					                    unsigned(a.reply.what), unsigned(a.error()));
					CHECK_MSG(false, text);
				}
			}
		}
	}
	// What they say.
	CHECK(ask(left, B_GET_PROPERTY, direct("InternalName")).text() == "left");
	CHECK(ask(wall.messenger, B_COUNT_PROPERTIES, direct("Handler")).number() == 3);
	CHECK(ask(app, B_COUNT_PROPERTIES, direct("Looper")).number() == 2);
	CHECK(ask(app, B_GET_PROPERTY, direct("Name")).text() == "application");
	CHECK(ask(left, B_GET_PROPERTY).reply.FindMessenger("result", &last) == B_OK && last == left);
	Answer all = ask(wall.messenger, B_GET_PROPERTY, direct("Handlers"));
	CHECK(all.reply.FindMessenger("result", 2, &last) == B_OK &&
	      !all.reply.HasMessenger("result", 3));
	CHECK(ask(last, B_GET_PROPERTY, direct("InternalName")).text() == "right");
	// On the way there, the command does not count.
	CHECK(
	    ask(wall.messenger, B_SET_PROPERTY, direct("Colour"), item("Handler", 1), [](BMessage& m) {
		    (void)m.AddString("data", "red");
	    }).ok());
	CHECK(ask(left, B_GET_PROPERTY, direct("Colour")).text() == "red");
	CHECK(ask(wall.messenger, B_GET_PROPERTY, direct("Colour"), item("Handler", 2)).text() ==
	      "grey");
	CHECK(ask(wall.messenger, B_GET_PROPERTY, direct("InternalName"), item("Handler", 0)).text() ==
	      "wall");
	CHECK(ask(left, B_SET_PROPERTY, direct("Colour")).error() == B_NAME_NOT_FOUND);
	// What is not there.
	CHECK(ask(wall.messenger, B_GET_PROPERTY, item("Handler", 3)).refused(B_BAD_INDEX));
	CHECK(ask(wall.messenger, B_GET_PROPERTY, item("Handler", -1)).refused(B_BAD_INDEX));
	CHECK(ask(wall.messenger, B_GET_PROPERTY, other(B_REVERSE_INDEX_SPECIFIER, "Handler", 0))
	          .refused(B_BAD_INDEX));
	CHECK(ask(app, B_GET_PROPERTY, item("Looper", 9)).refused(B_BAD_INDEX));
	CHECK(ask(app, B_GET_PROPERTY, item("Looper", "nobody")).refused(B_NAME_NOT_FOUND));
	CHECK(ask(app, B_GET_PROPERTY, direct("Colour")).refused(B_BAD_SCRIPT_SYNTAX));
	CHECK(
	    ask(app, B_GET_PROPERTY, direct("Colour"), item("Looper", 0)).refused(B_BAD_SCRIPT_SYNTAX));
	CHECK(ask(app, 'what', direct("Handler")).refused(B_BAD_SCRIPT_SYNTAX));
	BMessage bare(B_INDEX_SPECIFIER);
	CHECK(ask(wall.messenger, B_GET_PROPERTY, [&](BMessage& m) {
		      (void)m.AddSpecifier(&bare);
	      }).refused(B_BAD_SCRIPT_SYNTAX));
	// The suites, from the most derived class on.
	Answer suites = ask(left, B_GET_SUPPORTED_SUITES);
	BPropertyInfo info;
	CHECK(suites.ok() &&
	      std::strcmp(suites.reply.GetString("suites"), "suite/x-vnd.kaos-painted") == 0);
	CHECK(std::strcmp(suites.reply.GetString("suites", 1, ""), "suite/vnd.Be-handler") == 0);
	CHECK(suites.reply.FindFlat("messages", &info) == B_OK && info.CountProperties() == 1 &&
	      std::strcmp(info.Properties()[0].name, "Colour") == 0);
	CHECK(suites.reply.FindFlat("messages", 1, &info) == B_OK && info.CountProperties() == 3);
	suites = ask(app, B_GET_SUPPORTED_SUITES);
	CHECK(suites.reply.HasString("suites", 2) && !suites.reply.HasString("suites", 3));
}

KTEST_CASE(script, forward)
{
	const Program program;
	const Wall wall;
	for (int i = 0; i < 200; i++) {
		const Answer a = ask(program.app_messenger, B_GET_PROPERTY, direct("Colour"),
		                     item("Handler", 1 + i % 2), item("Looper", "wall"));
		CHECK_MSG(a.reply.what != B_NO_REPLY, "the one who asked got no answer");
		CHECK(a.ok() && a.text() == "grey" && a.reply.GetInt64("thread", 0) == wall.thread);
	}
	// By the application to itself, which would hang if the message still counted as its own.
	CHECK(ask(program.app_messenger, B_GET_PROPERTY, direct("Name"), item("Looper", 0)).text() ==
	      "application");
	CHECK(ask(program.app_messenger, B_GET_PROPERTY, item("Looper", "wall")).ok());
	// The other one is on its way out.
	for (int i = 0; i < 50; i++) {
		auto* const brief = new BLooper("brief");
		(void)brief->Run();
		std::thread quits([&] {
			if (brief->Lock()) {
				brief->Quit();
			}
		});
		const Answer a = ask(program.app_messenger, B_GET_PROPERTY, direct("InternalName"),
		                     item("Looper", "brief"));
		CHECK(a.sent == B_OK &&
		      (a.text() == "brief" || a.reply.what == B_NO_REPLY || a.refused(B_NAME_NOT_FOUND)));
		quits.join();
	}
}

namespace {

class Sends : public BHandler // everything to the other one
{
  public:
	BHandler* to = nullptr;
	int32 asked = 0;
	BHandler* ResolveSpecifier(BMessage* message, int32, BMessage*, int32, const char*) override
	{
		if (++asked > 100'000) { // the control ends too
			BMessage reply('ever');
			(void)message->SendReply(&reply);
			return nullptr;
		}
		return to;
	}
};

} // namespace

KTEST_CASE(script, loop)
{
	auto* const looper = new BLooper("loop");
	auto* const a = new Sends;
	auto* const b = new Sends;
	a->to = b;
	b->to = a;
	looper->AddHandler(a);
	looper->AddHandler(b);
	const BMessenger to(a);
	(void)looper->Run();
	const Answer answer = ask(to, B_GET_PROPERTY, direct("Anything"));
	CHECK_MSG(answer.reply.what != 'ever', "a message goes back and forth without end");
	CHECK(answer.refused(B_BAD_SCRIPT_SYNTAX));
	Sends lost; // of no looper
	(void)looper->Lock();
	a->to = &lost;
	looper->Unlock();
	CHECK(ask(to, B_GET_PROPERTY, direct("Anything")).reply.what == B_NO_REPLY);
	(void)looper->Lock();
	delete a;
	delete b;
	looper->Quit();
}

namespace {

bool same(const char* a, const char* b)
{
	return a == nullptr || b == nullptr ? a == b : std::strcmp(a, b) == 0;
}
void compare(kaos::ktest::Context& kt_, const BPropertyInfo& a, const BPropertyInfo& b)
{
	REQUIRE(a.CountProperties() == b.CountProperties() && a.CountValues() == b.CountValues());
	for (int32 i = 0; i < a.CountProperties(); i++) {
		const property_info& p = a.Properties()[i];
		const property_info& q = b.Properties()[i];
		CHECK(same(p.name, q.name) && same(p.usage, q.usage) && p.extra_data == q.extra_data);
		CHECK(std::ranges::equal(p.commands, q.commands) &&
		      std::ranges::equal(p.specifiers, q.specifiers) &&
		      std::ranges::equal(p.types, q.types));
		for (int c = 0; c < 3; c++) {
			for (int n = 0; n < 5; n++) {
				CHECK(same(p.ctypes[c].pairs[n].name, q.ctypes[c].pairs[n].name) &&
				      p.ctypes[c].pairs[n].type == q.ctypes[c].pairs[n].type);
			}
		}
	}
	for (int32 i = 0; i < a.CountValues(); i++) {
		const value_info& v = a.Values()[i];
		const value_info& w = b.Values()[i];
		CHECK(same(v.name, w.name) && same(v.usage, w.usage) && v.value == w.value &&
		      v.kind == w.kind && v.extra_data == w.extra_data);
	}
}

} // namespace

KTEST_CASE(script, info)
{
	property_info properties[] = {
	    {"Frame",
		 {B_GET_PROPERTY, B_SET_PROPERTY, 0},
		 {B_DIRECT_SPECIFIER, 0},
		 "where",
		 3,
		 {B_RECT_TYPE}},
	    {"Any", {0}, {0}, nullptr, 0},
	    {"Full",
		 {1, 2, 3, 4, 5, 6, 7, 8, 9, 10},
		 {1, 2, 3, 4, 5, 6, 7, 8, 9, 10},
		 "",
		 0xFFFFFFFF,
		 {1, 2, 3, 4, 5, 6, 7, 8, 9, 10},
		 {{{{"a", 1}, {"b", 2}, {"c", 3}, {"d", 4}, {"e", 5}}}, {{{"f", 6}}}, {{{"g", 7}}}}},
	    {}};
	value_info values[] = {{"Backup", 'back', B_COMMAND_KIND, "saves", 1},
	                       {"Kind", 'kind', B_TYPE_CODE_KIND, nullptr, 0},
	                       {}};
	const BPropertyInfo info(properties, values);
	const ssize_t size = info.FlattenedSize();
	REQUIRE(size > 0);
	std::vector<char> flat(static_cast<size_t>(size));
	CHECK(info.Flatten(flat.data(), size - 1) != B_OK && info.Flatten(flat.data(), size) == B_OK);
	BPropertyInfo back;
	CHECK(back.CountProperties() == 0 && back.CountValues() == 0);
	CHECK(back.Unflatten('abcd', flat.data(), size) == B_BAD_TYPE);
	REQUIRE(back.Unflatten(B_PROPERTY_INFO_TYPE, flat.data(), size) == B_OK);
	compare(kt_, info, back);
	const BPropertyInfo nothing;
	std::vector<char> empty(static_cast<size_t>(nothing.FlattenedSize()));
	CHECK(nothing.Flatten(empty.data(), ssize_t(empty.size())) == B_OK);
	// Matches.
	BMessage get(B_GET_PROPERTY);
	BMessage run(B_EXECUTE_PROPERTY);
	uint32 extra = 0;
	CHECK(back.FindMatch(&get, 0, nullptr, B_DIRECT_SPECIFIER, "Frame", &extra) == 0 && extra == 3);
	CHECK(back.FindMatch(&run, 0, nullptr, B_DIRECT_SPECIFIER, "Frame") == B_ERROR);
	CHECK_MSG(back.FindMatch(&run, 1, nullptr, B_DIRECT_SPECIFIER, "Frame") == 0,
	          "a command was compared on the way");
	CHECK(back.FindMatch(&get, 0, nullptr, B_NAME_SPECIFIER, "Frame") == B_ERROR &&
	      back.FindMatch(&run, 0, nullptr, 77, "Any") == 1);
	CHECK(back.FindMatch(&get, 0, nullptr, B_DIRECT_SPECIFIER, "frame") == B_ERROR);
	// A stranger's: longer lists than there is room for, no name, and anything at all.
	BMessage hostile(B_PROPERTY_INFO_TYPE);
	BMessage one;
	(void)one.AddString("name", "Long");
	for (uint32 i = 1; i <= 40; i++) {
		(void)one.AddUInt32("command", i);
	}
	(void)hostile.AddMessage("property", &one);
	const auto read = [&](const BMessage& m) {
		std::vector<char> bytes(static_cast<size_t>(m.FlattenedSize()));
		(void)m.Flatten(bytes.data(), ssize_t(bytes.size()));
		return back.Unflatten(B_PROPERTY_INFO_TYPE, bytes.data(), ssize_t(bytes.size()));
	};
	CHECK(read(hostile) == B_OK && back.CountProperties() == 1 &&
	      back.Properties()[0].commands[9] == 10);
	const BMessage nameless;
	(void)hostile.AddMessage("property", &nameless);
	CHECK(read(hostile) == B_BAD_VALUE && back.CountProperties() == 1); // as it was
	std::mt19937 random(1);
	int good = 0;
	for (int i = 0; i < 20'000; i++) {
		std::vector<char> bytes = flat;
		for (uint32 n = random() % 4 + 1; n != 0; n--) {
			bytes[random() % bytes.size()] = char(random());
		}
		if (random() % 8 == 0) {
			bytes.resize(random() % bytes.size());
		}
		BPropertyInfo read_back;
		if (read_back.Unflatten(B_PROPERTY_INFO_TYPE, bytes.data(), ssize_t(bytes.size())) ==
		    B_OK) {
			good++;
			(void)read_back.FlattenedSize();
		}
	}
	CHECK(good > 0);
}
