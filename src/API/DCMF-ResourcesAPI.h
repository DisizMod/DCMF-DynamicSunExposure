#pragma once

#include <limits>

// For modders: copy this file into your own project to register values DCMF's conditions and channels can read
namespace DCMF_API::Resources
{
	enum class InterfaceVersion : std::uint8_t
	{
		V1,

		// Adds texture providers, settings and channels
		V2,

		Latest = V2
	};

	// What a resource holds
	enum class ValueType : std::uint8_t
	{
		Number,
		Form,

		// Several forms at once: what an actor wears, its keywords, its factions
		FormSet,

		// Several texts at once, matched exactly and whatever their case: the names of what an actor wears
		TextSet
	};

	// Whose value it is: each actor's own, or one for every actor
	enum class Scope : std::uint8_t
	{
		Actor,
		World
	};

	// How its value stays current
	enum class Refresh : std::uint8_t
	{
		// Written by its plugin through SetNumber or SetForm, and held until written again
		Stored,

		// Read through its gatherer once per DCMF tick
		EveryTick,

		// Read through its gatherer at most once every intervalSeconds
		Interval,

		// Read through its gatherer, and held until its plugin calls Invalidate
		Invalidated
	};

	enum class APIResult : std::uint8_t
	{
		// Done
		OK,

		// No resource of that key is registered
		NotFound,

		// The key is empty, holds a character other than letters, digits, '.', '_' and '-', or is already registered
		InvalidKey,

		// The resource holds another type of value
		WrongType,

		// An actor was given for a resource for every actor, or none for a per-actor one
		WrongScope,

		// A value set on a resource DCMF gathers, or Invalidate called on a stored one
		WrongRefresh,

		// A gathered resource registered without a gatherer
		NoGatherer,

		// A condition with no name, or with a name a condition already has
		InvalidName,

		// A channel nothing drives for the actor: no modifier or clip sets it, or DCMF does not track the actor
		NotDriven
	};

	// What a condition a plugin adds asks of one of its resources
	enum class ConditionTest : std::uint8_t
	{
		// A number resource compared with a number the author writes
		Compare,

		// A form or form set resource holding a form the author picks
		HasForm,

		// A text set resource holding a text the author writes, whatever its case
		HasText,

		// A number resource that is not 0: a yes/no row with nothing to fill in, as IsFemale is, negated for "not"
		IsTrue
	};

	// A condition a plugin adds as a test of one of its resources: DCMF draws its row, saves it, and compiles it as it
	// does its own, merged with the rows beside it that test the same resource
	struct ConditionInfo
	{
		const char* name = nullptr;         // as files write it and the picker lists it, "Arousal"
		const char* description = nullptr;  // one sentence
		const char* resource = nullptr;     // the key of the resource it tests
		ConditionTest test = ConditionTest::Compare;
		const char* operandName = nullptr;           // what the author fills in, "Arousal"
		RE::FormType formType = RE::FormType::None;  // HasForm: the forms the picker offers; any when None
	};

	// Where a set resource writes its members, one call each, so no container crosses between the two plugins
	class ISetSink
	{
	public:
		virtual void AddForm(RE::FormID a_form) noexcept = 0;
		virtual void AddText(const char* a_text) noexcept = 0;
	};

	// How DCMF reads a gathered resource: on the main thread, during its tick; the subject is the actor, or nullptr for
	// a resource for every actor
	class IGatherer
	{
	public:
		virtual ~IGatherer() = default;

		/// <summary>The number now; NaN when there is none.</summary>
		virtual float GatherNumber([[maybe_unused]] RE::TESObjectREFR* a_subject) noexcept { return std::numeric_limits<float>::quiet_NaN(); }

		/// <summary>The form now; nullptr when there is none.</summary>
		virtual RE::TESForm* GatherForm([[maybe_unused]] RE::TESObjectREFR* a_subject) noexcept { return nullptr; }

		/// <summary>The set now, member by member into the sink; nothing when it is empty.</summary>
		virtual void GatherSet([[maybe_unused]] RE::TESObjectREFR* a_subject, [[maybe_unused]] ISetSink& a_out) noexcept {}
	};

	// Told on the main thread, during DCMF's tick, as DCMF starts and stops tracking an actor; what DCMF held for an
	// actor, a stored resource's values too, is dropped when it stops, so the plugin writes them again when it starts
	class IActorListener
	{
	public:
		virtual ~IActorListener() = default;

		/// <summary>DCMF tracks the actor from now on: it came within range, or is being inspected.</summary>
		virtual void OnActorTracked([[maybe_unused]] RE::TESObjectREFR* a_actor) noexcept {}

		/// <summary>DCMF no longer tracks the actor; what it held for it is gone.</summary>
		virtual void OnActorUntracked([[maybe_unused]] RE::FormID a_actor) noexcept {}
	};

	// Textures a plugin makes for an actor: where DCMF takes a texture path, "provider:<name>" asks the provider of that
	// name instead of loading a file; an overlay's diffuse and normal map take it. A provider is one texture: a plugin
	// that makes a diffuse and a normal map registers a provider for each
	class ITextureProvider
	{
	public:
		virtual ~ITextureProvider() = default;

		/// <summary>
		/// The texture for an actor's skin part, painted for the UV layout named, asked on the main thread as what uses
		/// it is built and after InvalidateTexture. DCMF holds its own reference to it.
		/// </summary>
		/// <param name="a_part">"Head", "Body", "Hands", "Feet" or "Penis"</param>
		/// <param name="a_uv">The layout, as body types name it; hands and feet are painted for the body's</param>
		/// <param name="a_geometry">The skin shape it draws over, an overlay's; nullptr where it goes on every skin shape of the part</param>
		/// <param name="a_under">A skin set's: the texture the slot holds without it, the part's own under an Overwrite row, what the
		/// rows below resolved under a Merge one. nullptr for an overlay's</param>
		/// <param name="a_underVersion">Moves whenever what a_under holds may have changed though it is the same texture, as when a
		/// provider below rewrote it and invalidated it; 0 for a file or the part's own. A texture made from a_under is made again
		/// when it moves</param>
		/// <returns>The texture; nullptr while there is none, and DCMF asks again on later frames</returns>
		virtual RE::NiSourceTexture* GetTexture(RE::Actor* a_actor, const char* a_part, const char* a_uv, RE::BSGeometry* a_geometry, RE::NiSourceTexture* a_under, std::uint64_t a_underVersion) noexcept = 0;

		/// <summary>
		/// An actor started drawing one of the provider's textures, or stopped drawing the last of them: its overlays
		/// came off, or DCMF stopped tracking it. Main thread, during DCMF's tick.
		/// </summary>
		virtual void OnActorUsing([[maybe_unused]] RE::FormID a_actor, [[maybe_unused]] bool a_bUsing) noexcept {}

		/// <summary>Every DCMF tick, for each actor drawing one of the provider's textures. Main thread.</summary>
		/// <param name="a_seconds">Real seconds since the last update for the actor; 0 on the first</param>
		virtual void Update([[maybe_unused]] RE::Actor* a_actor, [[maybe_unused]] float a_seconds) noexcept {}
	};

	// What a setting is drawn as
	enum class SettingType : std::uint8_t
	{
		// A checkbox; its value 0 or 1
		Bool,

		// A slider between min and max
		Number,

		// A whole-number slider between min and max
		Integer,

		// One of the choices by name; its value the choice's index
		Choice,

		// A button; it has no value, and pressing it calls OnAction
		Action,

		// Rows for the actor selected in DCMF's menu, a button on each; it has no value, the rows come from GetRows and a
		// press calls OnRowAction. Its format is the buttons' text
		List
	};

	// One row of a List setting
	struct SettingRow
	{
		char label[128]{};       // "Iron Armor (Skyrim.esm 0x12E4B)"
		std::uint64_t id = 0;    // handed back when its button is pressed
		bool bDisabled = false;  // its button drawn greyed out, as one already done
	};

	// A foldable section of a plugin's block in DCMF's Plugins tab; sections are drawn in the order registered, each
	// with its settings first and its child sections after
	struct SectionInfo
	{
		const char* path = nullptr;         // "Tan/Generation": '/' nests it under the section "Tan"
		const char* label = nullptr;        // the heading; the path's last part when none
		const char* description = nullptr;  // optional, shown by the heading's help marker
		bool bClosed = false;               // folded until opened
	};

	// A setting a plugin shows in DCMF's Plugins tab: DCMF draws it, keeps its value in DCMF/Plugins/<plugin>.ini and hands it back
	struct SettingInfo
	{
		const char* key = nullptr;          // unique within the plugin, "blur"; letters, digits, '.', '_' and '-'
		const char* section = nullptr;      // the section's path, "Tan/Generation"; none for the top. A path not registered is drawn open, labelled by its last part
		const char* label = nullptr;        // "Blur width"
		const char* description = nullptr;  // optional, one sentence, shown by its help marker
		SettingType type = SettingType::Number;
		float defaultValue = 0.f;           // Bool 0 or 1, Choice the index
		float min = 0.f;                    // Number and Integer
		float max = 1.f;
		float step = 0.f;                   // Number and Integer: values snap to min plus a multiple of it; 0 for none
		const char* format = nullptr;       // Number: as printf, "%.2f units"; "%.2f" when none
		bool bLogarithmic = false;          // Number: the slider moves by ratio
		const char* const* choices = nullptr;  // Choice: the names, copied
		std::uint32_t choiceCount = 0;
		bool bSameLine = false;             // drawn beside the setting before it, as a row of buttons
		const char* visibleIf = nullptr;    // "softening=3,4;scale=1": shown only while each named setting of the plugin has one of its values; none for always
	};

	// Told a plugin's setting values. Called on the thread that registers a setting, then from DCMF's menu as the user
	// edits; work that has to run on the main thread is queued from here
	class ISettingsListener
	{
	public:
		virtual ~ISettingsListener() = default;

		/// <summary>A setting's value: once as it is registered, saved or default, then on each change.</summary>
		virtual void OnSettingChanged(const char* a_key, float a_value) noexcept = 0;

		/// <summary>An Action setting's button was pressed.</summary>
		virtual void OnAction([[maybe_unused]] const char* a_key) noexcept {}

		/// <summary>A List setting's rows for an actor, at most a_max of them into a_rows. DCMF's menu, each frame it shows them.</summary>
		/// <returns>How many rows it wrote</returns>
		virtual std::uint32_t GetRows([[maybe_unused]] const char* a_key, [[maybe_unused]] RE::Actor* a_actor, [[maybe_unused]] SettingRow* a_rows, [[maybe_unused]] std::uint32_t a_max) noexcept { return 0; }

		/// <summary>A List setting's row button was pressed, for the row's id. DCMF's menu.</summary>
		virtual void OnRowAction([[maybe_unused]] const char* a_key, [[maybe_unused]] std::uint64_t a_id) noexcept {}
	};

	// What a channel a plugin adds holds
	enum class ChannelType : std::uint8_t
	{
		// A number between min and max, eased and blended as DCMF's own
		Number,

		// A colour, red, green and blue from 0 to 1
		Colour,

		// One name from a list: the fixed choices, then any the listener adds
		Choice
	};

	// A channel a plugin adds: modifiers and clips drive it as they drive DCMF's own, and the plugin reads what it came to
	// for each actor. Files write it "plugin:<plugin>.<key>"
	struct ChannelInfo
	{
		const char* key = nullptr;          // unique within the plugin, "tanTint"; letters, digits, '.', '_' and '-'
		const char* label = nullptr;        // as the picker lists it; the key when none
		const char* group = nullptr;        // optional, listed under the plugin's name and this
		const char* description = nullptr;  // optional, one sentence
		ChannelType type = ChannelType::Number;
		float min = 0.f;                    // Number
		float max = 1.f;
		float defaultValue = 0.f;           // Number: where a new row's slider starts
		const char* const* choices = nullptr;  // Choice: the names, copied
		std::uint32_t choiceCount = 0;
	};

	// Where a Choice channel's listener writes the names it offers, one call each
	class IChoiceSink
	{
	public:
		virtual void AddChoice(const char* a_name, const char* a_group) noexcept = 0;
	};

	// Told about a plugin's channels. DCMF keeps it, so it has to live as long as the game does
	class IChannelListener
	{
	public:
		virtual ~IChannelListener() = default;

		/// <summary>What one of the plugin's channels came to for an actor changed, or nothing drives it any more. Main thread, during DCMF's tick.</summary>
		virtual void OnChannelChanged([[maybe_unused]] RE::FormID a_actor, [[maybe_unused]] const char* a_key) noexcept {}

		/// <summary>A Choice channel's names beyond its fixed choices, as its picker opens; a_group may be nullptr. DCMF's menu.</summary>
		virtual void ListChoices([[maybe_unused]] const char* a_key, [[maybe_unused]] IChoiceSink& a_out) noexcept {}
	};

	struct ResourceInfo
	{
		const char* key = nullptr;          // what conditions and channels name it by, "mymod.wetness"
		const char* displayName = nullptr;  // optional
		const char* description = nullptr;  // optional, one sentence
		ValueType type = ValueType::Number;
		Scope scope = Scope::Actor;
		Refresh refresh = Refresh::Stored;
		float intervalSeconds = 1.f;  // Interval only
		bool bFeed = false;           // offered to channels as a value to drive them by
		float defaultNumber = 0.f;    // what it holds before anything is set or gathered
		RE::FormID defaultForm = 0;
	};

	class IResourcesInterface1
	{
	public:
		/// <summary>
		/// Registers a resource; call it once the game's data is loaded. DCMF copies the info and keeps the gatherer,
		/// which has to live as long as the game does.
		/// </summary>
		/// <param name="a_gatherer">How DCMF reads it; nullptr for a stored resource</param>
		/// <returns>OK, InvalidKey, NoGatherer</returns>
		[[nodiscard]] virtual APIResult RegisterResource(const ResourceInfo& a_info, IGatherer* a_gatherer) noexcept = 0;

		/// <summary>
		/// Sets a stored number resource. Any thread.
		/// </summary>
		/// <param name="a_subject">The actor, for a per-actor resource; nullptr for a resource for every actor</param>
		/// <returns>OK, NotFound, WrongType, WrongScope, WrongRefresh</returns>
		[[nodiscard]] virtual APIResult SetNumber(const char* a_key, RE::TESObjectREFR* a_subject, float a_value) noexcept = 0;

		/// <summary>
		/// Sets a stored form resource. Any thread.
		/// </summary>
		/// <param name="a_subject">The actor, for a per-actor resource; nullptr for a resource for every actor</param>
		/// <param name="a_form">The form; nullptr for none</param>
		/// <returns>OK, NotFound, WrongType, WrongScope, WrongRefresh</returns>
		[[nodiscard]] virtual APIResult SetForm(const char* a_key, RE::TESObjectREFR* a_subject, RE::TESForm* a_form) noexcept = 0;

		/// <summary>
		/// Drops what DCMF holds of a gathered resource, so it is read again when next needed. Any thread.
		/// </summary>
		/// <param name="a_subject">The actor; nullptr for every actor</param>
		/// <returns>OK, NotFound, WrongRefresh</returns>
		[[nodiscard]] virtual APIResult Invalidate(const char* a_key, RE::TESObjectREFR* a_subject) noexcept = 0;

		/// <summary>
		/// Adds a condition testing one of the plugin's resources; call it once the game's data is loaded, before any
		/// DCMF mod is read. DCMF copies the info.
		/// </summary>
		/// <returns>OK, InvalidName, NotFound when the resource is not registered yet</returns>
		[[nodiscard]] virtual APIResult RegisterCondition(const ConditionInfo& a_info) noexcept = 0;

		/// <summary>
		/// Adds a listener told as DCMF starts and stops tracking an actor. DCMF keeps it, so it has to live as long as
		/// the game does. Any thread.
		/// </summary>
		/// <returns>OK</returns>
		[[nodiscard]] virtual APIResult AddActorListener(IActorListener* a_listener) noexcept = 0;
	};

	class IResourcesInterface2 : public IResourcesInterface1
	{
	public:
		/// <summary>
		/// Registers a texture provider under a name texture paths give as "provider:<name>". DCMF keeps it, so it has to
		/// live as long as the game does. Any thread.
		/// </summary>
		/// <returns>OK, InvalidName when the name is empty or taken</returns>
		[[nodiscard]] virtual APIResult RegisterTextureProvider(const char* a_name, ITextureProvider* a_provider) noexcept = 0;

		/// <summary>
		/// Tells DCMF a provider's textures changed, so what uses them asks again. Any thread. A provider that rewrites a texture
		/// in place has to call it: nothing else can tell, and what a skin set stacks over the texture would stay as it was.
		/// </summary>
		/// <param name="a_actor">The actor; nullptr for every actor</param>
		/// <returns>OK, NotFound when no provider has the name</returns>
		[[nodiscard]] virtual APIResult InvalidateTexture(const char* a_name, RE::TESObjectREFR* a_actor) noexcept = 0;

		/// <summary>
		/// Adds a section to the plugin's block in DCMF's Plugins tab, to give it a label, a description or start it folded.
		/// DCMF copies the info. Any thread.
		/// </summary>
		/// <returns>OK, InvalidKey when the path is empty or the plugin has it already</returns>
		[[nodiscard]] virtual APIResult RegisterSection(const SectionInfo& a_info) noexcept = 0;

		/// <summary>
		/// Adds a setting to the plugin's block in DCMF's Plugins tab; the listener is told its saved or default value
		/// before this returns. DCMF copies the info and keeps the listener, which has to live as long as the game does.
		/// </summary>
		/// <returns>OK, InvalidKey when the key is empty, malformed or the plugin has it already</returns>
		[[nodiscard]] virtual APIResult RegisterSetting(const SettingInfo& a_info, ISettingsListener* a_listener) noexcept = 0;

		/// <summary>
		/// Sets one of the plugin's settings, as a preset moves others; DCMF saves it and shows it, and the listener is told
		/// it. Any thread.
		/// </summary>
		/// <returns>OK, NotFound</returns>
		[[nodiscard]] virtual APIResult SetSetting(const char* a_key, float a_value) noexcept = 0;

		/// <summary>
		/// Adds a channel modifiers and clips can drive; call it once the game's data is loaded, before any DCMF mod is read.
		/// DCMF copies the info and keeps the listener, which has to live as long as the game does.
		/// </summary>
		/// <param name="a_listener">Told what changes, and a Choice channel's further names; nullptr for none</param>
		/// <returns>OK, InvalidKey when the key is empty, malformed or the plugin has it already</returns>
		[[nodiscard]] virtual APIResult RegisterChannel(const ChannelInfo& a_info, IChannelListener* a_listener) noexcept = 0;

		/// <summary>What a Number channel of the plugin came to for an actor. Main thread.</summary>
		/// <returns>OK, NotFound, WrongType, NotDriven</returns>
		[[nodiscard]] virtual APIResult GetChannelNumber(RE::Actor* a_actor, const char* a_key, float& a_out) noexcept = 0;

		/// <summary>What a Colour channel of the plugin came to for an actor, red, green and blue into a_rgb. Main thread.</summary>
		/// <returns>OK, NotFound, WrongType, NotDriven</returns>
		[[nodiscard]] virtual APIResult GetChannelColour(RE::Actor* a_actor, const char* a_key, float* a_rgb) noexcept = 0;

		/// <summary>The name a Choice channel of the plugin came to for an actor, cut to fit a_size with its terminator. Main thread.</summary>
		/// <returns>OK, NotFound, WrongType, NotDriven</returns>
		[[nodiscard]] virtual APIResult GetChannelChoice(RE::Actor* a_actor, const char* a_key, char* a_out, std::uint32_t a_size) noexcept = 0;
	};

	using IResourcesInterface = IResourcesInterface2;

	using _RequestPluginAPI_Resources = IResourcesInterface* (*)(InterfaceVersion a_interfaceVersion, const char* a_pluginName, REL::Version a_pluginVersion);

	/// <summary>
	/// Requests DCMF's resources interface; call it once the game's data is loaded.
	/// </summary>
	/// <param name="a_interfaceVersion">The interface version to request</param>
	/// <returns>The interface, or nullptr when DCMF is not loaded or the version is not supported</returns>
	inline IResourcesInterface* GetAPI(InterfaceVersion a_interfaceVersion = InterfaceVersion::Latest)
	{
		static IResourcesInterface* api = nullptr;
		if (api) {
			return api;
		}
		const auto module = GetModuleHandleW(L"DCMF.dll");
		const auto request = module ? reinterpret_cast<_RequestPluginAPI_Resources>(GetProcAddress(module, "RequestPluginAPI_Resources")) : nullptr;
		if (!request) {
			return nullptr;
		}
		const auto plugin = SKSE::PluginDeclaration::GetSingleton();
		api = request(a_interfaceVersion, plugin->GetName().data(), plugin->GetVersion());
		return api;
	}
}
