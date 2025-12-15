// election.h
#pragma once
#include <string>
#include <vector>

// 初始化所有节点列表（在 main 启动时调用一次）
void election_init_nodes(const std::vector<std::string>& nodes);

// 触发选主（心跳发现 leader dead 或收到 ELECT 时调用）
void trigger_election();

// 处理收到的新 leader 广播
void election_on_coordinator(const std::string& leader_id);


