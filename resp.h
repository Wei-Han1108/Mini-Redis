// resp.h
#pragma once
#include <cstdio>
#include <string>
#include <vector>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
// ---------- low-level helpers ----------
bool read_line_crlf(FILE* fp, std::string& out);
bool read_exact(FILE* fp, std::string& out, size_t n);

// ---------- RESP parsing ----------
bool parse_resp_command(FILE* fp, std::vector<std::string>& argv);

// ---------- RESP replies ----------
void resp_simple(FILE* fp, const std::string& s);
void resp_error(FILE* fp, const std::string& msg);
void resp_integer(FILE* fp, long long x);
void resp_bulk(FILE* fp, const std::string& s);
void resp_nil(FILE* fp);
void resp_array_header(FILE* fp, size_t n);
void resp_array(FILE* fp, const std::vector<std::string>& arr);
bool read_resp_array(FILE* fp, std::vector<std::string>& out);
bool read_exact(FILE* fp, void* buf, size_t n);
// ---------- RESP client-side sender ----------
void send_resp_command(FILE* fp, const std::vector<std::string>& args);

bool connect_to(const std::string& node_id, FILE** out_fp);

void send_cmd(FILE* fp, const std::vector<std::string>& args);