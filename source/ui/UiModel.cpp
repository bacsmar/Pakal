#include "ui/UiModel.h"

#include "IUIManager.h"
#include "LogMgr.h"

#include <cstdlib>

namespace Pakal
{
	int UiModel::Command::argument(size_t index, int otherwise) const
	{
		if (index >= arguments.size() || arguments[index].empty()) return otherwise;
		char* end = nullptr;
		const long value = std::strtol(arguments[index].c_str(), &end, 10);
		return end && *end == '\0' ? int(value) : otherwise;
	}

	UiModel::UiModel(IUIManager* ui, const std::string& name, const nlohmann::json& initial, const std::vector<std::string>& commands)
		: m_ui(ui), m_name(name)
	{
		if (!m_ui || !initial.is_object()) return;
		if (!m_ui->create_data_model(name, initial.dump()))
		{
			LOG_WARNING("[UiModel] the model %s was not made (taken, or no interface)", name.c_str());
			return;
		}
		for (auto it = initial.begin(); it != initial.end(); ++it) m_values[it.key()] = *it;
		for (const std::string& command : commands)
		{
			m_ui->add_data_event(name, command, [this, command](const std::vector<std::string>& arguments)
			{
				std::lock_guard<std::mutex> lock(m_mutex);   // the interface's thread
				m_pending.push_back({ command, arguments });
			});
		}
		m_valid = true;
	}

	UiModel::~UiModel()
	{
		if (m_valid) m_ui->remove_data_model(m_name);
	}

	bool UiModel::set(const std::string& variable, const nlohmann::json& value)
	{
		auto found = m_values.find(variable);
		if (found == m_values.end()) return false;
		if (found->second == value) return true;
		found->second = value;
		if (m_valid) m_ui->set_data(m_name, variable, value.dump());
		return true;
	}

	const nlohmann::json& UiModel::get(const std::string& variable) const
	{
		static const nlohmann::json none;
		auto found = m_values.find(variable);
		return found == m_values.end() ? none : found->second;
	}

	std::vector<UiModel::Command> UiModel::commands()
	{
		std::lock_guard<std::mutex> lock(m_mutex);
		std::vector<Command> taken;
		taken.swap(m_pending);
		return taken;
	}
}
