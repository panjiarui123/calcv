#include "raylib/raylib.h"
#include "favicon.h"
#include "updater.h"
#include <stack>
#include <string>
#include <vector>
#include <cstring>
#include <fstream>
#include <cctype>
#include <cmath>
#include <stdexcept>
#include <unordered_map>
#include <iostream>
#include <processthreadsapi.h>
#include <windef.h>
#include <minwinbase.h>
#include <synchapi.h>
#include <winbase.h>
#include <filesystem>
#include <complex>
#include <chrono>
#include <iomanip>
#include <sstream>
#include <ctime>
#include <algorithm>
#include <random>
#include <thread>
#include <atomic>
#include <boost/multiprecision/cpp_int.hpp>
#include <boost/multiprecision/cpp_dec_float.hpp>
#include <botan/version.h>
#include <botan/auto_rng.h>
#include <botan/cipher_mode.h>
#include <botan/rsa.h>
#include <botan/pkcs8.h>
#include <botan/pubkey.h>
#include <botan/x509_key.h>
#include <botan/base64.h>
#include <botan/hex.h>
#include <botan/hash.h>
#include <botan/ml_kem.h>
#include <botan/secmem.h>
namespace fs = std::filesystem;
using BigInt = boost::multiprecision::cpp_int;
using BigFloat = boost::multiprecision::number<boost::multiprecision::cpp_dec_float<250>>;
using Complex = std::complex<BigFloat>;
int g_precision = 12;
BigFloat g_error_tolerance{"1e-25"};
static std::string sha256_file(const std::string& path) {
	auto hash = Botan::HashFunction::create("SHA-256");
	std::ifstream f(path, std::ios::binary);
	if (!f.is_open()) throw std::runtime_error("无法打开文件: " + path);
	std::vector<char> buf(65536);
	while (f) {
		f.read(buf.data(), (std::streamsize)buf.size());
		std::streamsize got = f.gcount();
		if (got > 0) hash->update(reinterpret_cast<const uint8_t*>(buf.data()), (size_t)got);
	}
	return Botan::hex_encode(hash->final_stdvec());
}
static BigFloat to_real(const Complex& z, const char* ctx) {
	if (boost::multiprecision::abs(z.imag()) > g_error_tolerance)
		throw std::runtime_error(std::string(ctx) + " 仅支持实值");
	return z.real();
}
namespace KEMWrap {
	inline std::pair<std::vector<uint8_t>, std::vector<uint8_t>> Keygen() {
		Botan::AutoSeeded_RNG rng;
		Botan::ML_KEM_PrivateKey priv(rng, Botan::ML_KEM_Mode::ML_KEM_1024);
		auto pub = priv.public_key();
		std::vector<uint8_t> pub_bytes = pub->public_key_bits();
		auto sec_bits = priv.private_key_bits();
		std::vector<uint8_t> priv_bytes(sec_bits.begin(), sec_bits.end());
		return {pub_bytes, priv_bytes};
	}
	inline std::vector<uint8_t> Encapsulate(const std::vector<uint8_t>& pub_bytes, Botan::secure_vector<uint8_t>& shared_key) {
		Botan::AutoSeeded_RNG rng;
		Botan::ML_KEM_PublicKey pub(pub_bytes, Botan::ML_KEM_Mode::ML_KEM_1024);
		Botan::PK_KEM_Encryptor enc(pub, "Raw");
		Botan::secure_vector<uint8_t> kem_ct;
		auto kem_res = enc.encrypt(rng, 32);
		shared_key = kem_res.shared_key();
		const auto& ct = kem_res.encapsulated_shared_key();
		kem_ct.assign(ct.begin(), ct.end());
		return std::vector<uint8_t>(kem_ct.begin(), kem_ct.end());
	}
	inline Botan::secure_vector<uint8_t> Decapsulate(const std::vector<uint8_t>& priv_bytes, const std::vector<uint8_t>& kem_ct) {
		Botan::ML_KEM_PrivateKey priv(priv_bytes, Botan::ML_KEM_Mode::ML_KEM_1024);
		Botan::AutoSeeded_RNG rng;
		Botan::PK_KEM_Decryptor dec(priv, rng, "Raw");
		return dec.decrypt(kem_ct, 32);
	}
}
Sound sndClick, sndEqual, sndError, sndType, sndUpdateStart, sndUpdateSuccess;
Sound sndUpdateFail, sndToggleOn, sndToggleOff, sndWindowOpen, sndCorrectPwd, sndWrongPwd;
void LoadAllSounds() {
	InitAudioDevice();
	if (!IsAudioDeviceReady()) return;
	sndClick = LoadSound("click.mp3");
	sndEqual = LoadSound("equal.mp3");
	sndError = LoadSound("error.mp3");
	sndType = LoadSound("type.mp3");
	sndUpdateStart = LoadSound("update_start.mp3");
	sndUpdateSuccess = LoadSound("update_success.mp3");
	sndUpdateFail = LoadSound("update_fail.mp3");
	sndToggleOn = LoadSound("toggle_on.mp3");
	sndToggleOff = LoadSound("toggle_off.mp3");
	sndWindowOpen = LoadSound("window_open.mp3");
	sndCorrectPwd = LoadSound("correct_pwd.mp3");
	sndWrongPwd = LoadSound("wrong_pwd.mp3");
}
void UnloadAllSounds() {
	if (!IsAudioDeviceReady()) return;
	UnloadSound(sndClick);
	UnloadSound(sndEqual);
	UnloadSound(sndError);
	UnloadSound(sndType);
	UnloadSound(sndUpdateStart);
	UnloadSound(sndUpdateSuccess);
	UnloadSound(sndUpdateFail);
	UnloadSound(sndToggleOn);
	UnloadSound(sndToggleOff);
	UnloadSound(sndWindowOpen);
	UnloadSound(sndCorrectPwd);
	UnloadSound(sndWrongPwd);
	CloseAudioDevice();
}

// ====================== 格式化输出 ======================
std::string formatBigFloat(const BigFloat& val) {
	if (val == 0) return "0";
	std::stringstream ss;
	ss << std::fixed << std::setprecision(g_precision) << val;
	std::string s = ss.str();
	if (s.find('.') != std::string::npos) {
		s.erase(s.find_last_not_of('0') + 1, std::string::npos);
		if (s.back() == '.') s.pop_back();
	}
	if (s == "-0") s = "0";
	return s;
}
static inline Complex c_sin(const Complex& z) {
	return Complex(boost::multiprecision::sin(z.real()) * boost::multiprecision::cosh(z.imag()),
	               boost::multiprecision::cos(z.real()) * boost::multiprecision::sinh(z.imag()));
}
static inline Complex c_cos(const Complex& z) {
	return Complex(boost::multiprecision::cos(z.real()) * boost::multiprecision::cosh(z.imag()),
	               -boost::multiprecision::sin(z.real()) * boost::multiprecision::sinh(z.imag()));
}
static inline Complex c_tan(const Complex& z) {
	Complex s = c_sin(z);
	Complex c = c_cos(z);
	if (c == Complex(0, 0)) throw std::runtime_error("除零");
	return s / c;
}
static inline Complex c_sqrt(const Complex& z) {
	BigFloat r = boost::multiprecision::sqrt(z.real() * z.real() + z.imag() * z.imag());
	if (r == 0) return Complex(0, 0);
	BigFloat x, y;
	if (z.real() >= 0) {
		x = boost::multiprecision::sqrt((r + z.real()) / BigFloat(2));
		y = z.imag() / (BigFloat(2) * x);
	} else {
		y = (z.imag() >= 0 || (z.imag() == 0 && boost::multiprecision::signbit(z.imag()) == 0))
		    ? boost::multiprecision::sqrt((r - z.real()) / BigFloat(2))
		    : -boost::multiprecision::sqrt((r - z.real()) / BigFloat(2));
		x = z.imag() / (BigFloat(2) * y);
	}
	return Complex(x, y);
}
static inline Complex c_exp(const Complex& z) {
	BigFloat eA = boost::multiprecision::exp(z.real());
	return Complex(eA * boost::multiprecision::cos(z.imag()),
	               eA * boost::multiprecision::sin(z.imag()));
}
static inline Complex c_ln(const Complex& z) {
	BigFloat r = boost::multiprecision::sqrt(z.real() * z.real() + z.imag() * z.imag());
	BigFloat theta = boost::multiprecision::atan2(z.imag(), z.real());
	return Complex(boost::multiprecision::log(r), theta);
}
class calculator {
public:
	static std::string calculate(std::string_view expr) {
		auto tokens = tokenize(expr);
		auto postfix = infixToPostfix(tokens);
		Complex result = evaluatePostfix(postfix);
		return formatComplex(result);
	}
	static Complex parseComplex(std::string_view s) {
		if (s == "i" || s == "+i") return Complex(0, 1);
		if (s == "-i") return Complex(0, -1);
		if (s.find('i') == std::string_view::npos) {
			return Complex(BigFloat(std::string(s)), 0);
		}
		std::string base(s);
		if (base.back() == 'i') base.pop_back();
		size_t signPos = std::string::npos;
		for (size_t k = base.size() - 1; k > 0; --k) {
			if ((base[k] == '+' || base[k] == '-') && base[k - 1] != 'e' && base[k - 1] != 'E') {
				signPos = k;
				break;
			}
		}
		if (signPos != std::string::npos) {
			BigFloat re = BigFloat(base.substr(0, signPos));
			std::string imStr = base.substr(signPos);
			BigFloat im = (imStr == "+" || imStr.empty()) ? BigFloat(1) : (imStr == "-" ? BigFloat(-1) : BigFloat(imStr));
			return Complex(re, im);
		}
		return Complex(0, BigFloat(base));
	}
private:
	struct Token {
		std::string value;
		bool isOperator;
	};
	static std::vector<Token> tokenize(std::string_view expr) {
		std::vector<Token> tokens;
		bool canBeUnary = true;
		for (size_t i = 0; i < expr.size();) {
			if (std::isspace(expr[i])) {
				++i;
				continue;
			}
			size_t j = i;
			if (expr[j] == '+' || expr[j] == '-') j++;
			bool seenDigit = false;
			while (j < expr.size() && (std::isdigit(expr[j]) || expr[j] == '.')) seenDigit = true, j++;
			if (j < expr.size() && (expr[j] == 'e' || expr[j] == 'E')) {
				j++;
				if (j < expr.size() && (expr[j] == '+' || expr[j] == '-')) j++;
				while (j < expr.size() && std::isdigit(expr[j])) j++;
			}
			bool isComplex = false;
			if (j < expr.size() && expr[j] == 'i') j++, isComplex = true;
			else if (j < expr.size() && (expr[j] == '+' || expr[j] == '-') && j + 1 < expr.size()) {
				size_t k = j + 1;
				while (k < expr.size() && (std::isdigit(expr[k]) || expr[k] == '.')) k++;
				if (k < expr.size() && expr[k] == 'i') j = k + 1, isComplex = true;
			}
			if (seenDigit || isComplex) {
				tokens.push_back({std::string(expr.substr(i, j - i)), false});
				i = j, canBeUnary = false;
				continue;
			}
			if (std::isalpha(expr[i])) {
				size_t j2 = i;
				while (j2 < expr.size() && std::isalpha(expr[j2])) j2++;
				tokens.push_back({std::string(expr.substr(i, j2 - i)), false});
				i = j2, canBeUnary = false;
			} else {
				char op = expr[i++];
				if (op == '-' && canBeUnary) tokens.push_back({"_", true}), canBeUnary = true;
				else {
					tokens.push_back({std::string(1, op), true});
					canBeUnary = (op == '(' || op == '+' || op == '-' || op == '*' || op == '/' || op == '^');
				}
			}
		}
		return tokens;
	}
	static std::vector<Token> infixToPostfix(const std::vector<Token>& tokens) {
		std::vector<Token> postfix;
		std::stack<Token> opStack;
		for (const auto& token : tokens) {
			if (!token.isOperator && !isFunction(token.value)) postfix.push_back(token);
			else if (isFunction(token.value)) opStack.push(token);
			else if (token.value == "(") opStack.push(token);
			else if (token.value == ")") {
				while (!opStack.empty() && opStack.top().value != "(") postfix.push_back(opStack.top()), opStack.pop();
				if (!opStack.empty()) opStack.pop();
				if (!opStack.empty() && isFunction(opStack.top().value)) postfix.push_back(opStack.top()), opStack.pop();
			} else {
				while (!opStack.empty()) {
					std::string topValue = opStack.top().value;
					if (topValue == "(") break;
					if (isFunction(topValue)) {
						postfix.push_back(opStack.top()), opStack.pop();
						continue;
					}
					char topOp = topValue[0];
					char currOpChar = token.value[0];
					if (currOpChar == '_') {
						if (getPrecedence(topOp) > getPrecedence(currOpChar)) postfix.push_back(opStack.top()), opStack.pop();
						else break;
					} else {
						if (getPrecedence(topOp) >= getPrecedence(currOpChar)) postfix.push_back(opStack.top()), opStack.pop();
						else break;
					}
				}
				opStack.push(token);
			}
		}
		while (!opStack.empty()) postfix.push_back(opStack.top()), opStack.pop();
		return postfix;
	}
	static Complex evaluatePostfix(const std::vector<Token>& postfix) {
		std::stack<Complex> stack;
		for (const auto& token : postfix) {
			if (isFunction(token.value)) {
				Complex a = stack.top();
				stack.pop(), stack.push(applyFunction(token.value, a));
			} else if (token.value == "_") {
				Complex a = stack.top();
				stack.pop(), stack.push(-a);
			} else if (token.isOperator) {
				Complex b = stack.top();
				stack.pop();
				Complex a = stack.top();
				stack.pop();
				stack.push(applyOperation(a, b, token.value[0]));
			} else {
				if (token.value == "pi") stack.push(Complex(boost::multiprecision::acos(BigFloat(-1)), 0));
				else if (token.value == "e") stack.push(Complex(boost::multiprecision::exp(BigFloat(1)), 0));
				else stack.push(parseComplex(token.value));
			}
		}
		return stack.empty() ? Complex(0, 0) : stack.top();
	}
	static inline Complex applyFunction(std::string_view func, const Complex& a) {
		if (func == "sin") return c_sin(a);
		if (func == "cos") return c_cos(a);
		if (func == "tan") return c_tan(a);
		if (func == "sqrt") return c_sqrt(a);
		if (func == "exp") return c_exp(a);
		if (func == "ln") return c_ln(a);
		if (func == "log" || func == "lg") return c_ln(a) / Complex(boost::multiprecision::log(BigFloat(10)), 0);
		if (func == "abs") return Complex(boost::multiprecision::sqrt(a.real() * a.real() + a.imag() * a.imag()), 0);
		throw std::runtime_error("未知函数");
	}
	static inline Complex applyOperation(const Complex& a, const Complex& b, char op) {
		switch (op) {
			case '+':
				return a + b;
			case '-':
				return a - b;
			case '*':
				return a * b;
			case '/':
				if (b == Complex(0, 0)) throw std::runtime_error("除零");
				return a / b;
			case '^':
				return c_exp(b * c_ln(a));
			default:
				throw std::invalid_argument("未知运算符");
		}
	}
	static inline bool isFunction(std::string_view token) {
		static const std::unordered_map<std::string_view, bool> functions = {
			{"sin", 1}, {"cos", 1}, {"tan", 1}, {"log", 1}, {"lg", 1},
			{"ln", 1}, {"exp", 1}, {"sqrt", 1}, {"abs", 1}
		};
		return functions.find(token) != functions.end();
	}
	static inline int getPrecedence(char op) {
		switch (op) {
			case '+':
			case '-':
				return 1;
			case '*':
			case '/':
				return 2;
			case '_':
				return 3;
			case '^':
				return 4;
			default:
				return 0;
		}
	}
	static std::string formatComplex(const Complex& c) {
		BigFloat r = c.real();
		BigFloat i = c.imag();
		if (boost::multiprecision::abs(r) < g_error_tolerance) r = BigFloat(0);
		if (boost::multiprecision::abs(i) < g_error_tolerance) i = BigFloat(0);
		if (i == 0) return formatBigFloat(r);
		if (r == 0) {
			if (i == 1) return "i";
			if (i == -1) return "-i";
			return formatBigFloat(i) + "i";
		}
		std::string res = formatBigFloat(r);
		if (i > 0) {
			res += "+";
			if (i == 1) res += "i";
			else res += formatBigFloat(i) + "i";
		} else {
			if (i == -1) res += "-i";
			else res += formatBigFloat(i) + "i";
		}
		return res;
	}
};

namespace Crypto {
	inline std::string base64_encode(const std::string& in) {
		return Botan::base64_encode(reinterpret_cast<const uint8_t*>(in.data()), in.size());
	}
	inline std::string base64_decode(const std::string& in) {
		auto decoded = Botan::base64_decode(in);
		return std::string(decoded.begin(), decoded.end());
	}
	inline std::string aes_encrypt(const std::string& plaintext, const Botan::secure_vector<uint8_t>& key) {
		Botan::AutoSeeded_RNG rng;
		auto enc = Botan::Cipher_Mode::create("AES-256/CBC/PKCS7", Botan::Cipher_Dir::Encryption);
		enc->set_key(key);
		auto iv = rng.random_vec(enc->default_nonce_length());
		enc->start(iv);
		Botan::secure_vector<uint8_t> pt(plaintext.begin(), plaintext.end());
		enc->finish(pt);
		std::string result(reinterpret_cast<const char*>(iv.data()), iv.size());
		result.append(reinterpret_cast<const char*>(pt.data()), pt.size());
		return result;
	}
	inline std::string aes_decrypt(const std::string& ciphertext_with_iv, const Botan::secure_vector<uint8_t>& key) {
		auto dec = Botan::Cipher_Mode::create("AES-256/CBC/PKCS7", Botan::Cipher_Dir::Decryption);
		dec->set_key(key);
		size_t iv_len = dec->default_nonce_length();
		if (ciphertext_with_iv.size() < iv_len) return "";
		std::vector<uint8_t> iv(ciphertext_with_iv.begin(), ciphertext_with_iv.begin() + iv_len);
		Botan::secure_vector<uint8_t> ct(ciphertext_with_iv.begin() + iv_len, ciphertext_with_iv.end());
		dec->start(iv), dec->finish(ct);
		return std::string(ct.begin(), ct.end());
	}
}
class read {
public:
	read(const std::string&) {}
	std::string cc1() {
		std::ifstream iif("password.txt");
		std::string line;
		if (!iif.is_open()) return "2675";
		std::getline(iif, line);
		iif.close();
		size_t c1 = line.find(':');
		size_t c2 = line.find(':', c1 + 1);
		if (c1 == std::string::npos) return "2675";
		if (c2 == std::string::npos) return "2675";
		std::string aesB64  = line.substr(0, c1);
		std::string kemB64  = line.substr(c1 + 1, c2 - c1 - 1);
		std::string privHex = line.substr(c2 + 1);
		try {
			auto priv_bytes = Botan::hex_decode(privHex);
			auto kem_raw = Botan::base64_decode(kemB64);
			std::vector<uint8_t> kem_ct(kem_raw.begin(), kem_raw.end());
			auto aes_key = KEMWrap::Decapsulate(priv_bytes, kem_ct);
			if (aes_key.size() != 32) return "2675";
			std::string ciphertext = Crypto::base64_decode(aesB64);
			std::string plain = Crypto::aes_decrypt(ciphertext, aes_key);
			return plain.empty() ? "2675" : plain;
		} catch (...) {
			return "2675";
		}
	}
};

class write {
public:
	write(const std::string&) {}
	bool cc2(const std::string& text) {
		std::ofstream oof("password.txt", std::ios::trunc);
		if (!oof.is_open()) return false;
		try {
			auto [pub_bytes, priv_bytes] = KEMWrap::Keygen();
			Botan::secure_vector<uint8_t> aes_key;
			std::vector<uint8_t> kem_ct = KEMWrap::Encapsulate(pub_bytes, aes_key);
			std::string ciphertext = Crypto::aes_encrypt(text, aes_key);
			std::string aesB64 = Botan::base64_encode(reinterpret_cast<const uint8_t*>(ciphertext.data()), ciphertext.size());
			std::string kemB64 = Botan::base64_encode(kem_ct.data(), kem_ct.size());
			std::string privHex = Botan::hex_encode(priv_bytes.data(), priv_bytes.size());
			oof << aesB64 << ":" << kemB64 << ":" << privHex;
			oof.close();
			return true;
		} catch (...) {
			return false;
		}
	}
};
bool make_file(std::string_view name) {
	std::ofstream file{std::string(name)};
	return file.is_open();
}
bool is_exist(const std::string& filename) {
	return std::filesystem::exists(filename);
}
static bool ParseColor(const std::string& s, Color& out) {
	int r, g, b, a;
	if (std::sscanf(s.c_str(), "{%d,%d,%d,%d}", &r, &g, &b, &a) == 4) {
		out = { (unsigned char)std::clamp(r, 0, 255), (unsigned char)std::clamp(g, 0, 255), (unsigned char)std::clamp(b, 0, 255), (unsigned char)std::clamp(a, 0, 255)};
		return true;
	}
	return false;
}
std::pair<Color, Color> readcolor() {
	Color left  = {30, 30, 45, 255};
	Color right = {70, 40, 80, 255};
	std::ifstream f("set.txt");
	if (!f.is_open()) return {left, right};
	std::string line;
	while (std::getline(f, line)) {
		if (line.rfind("colorleft:", 0) == 0)  ParseColor(line.substr(10), left);
		else if (line.rfind("colorright:", 0) == 0) ParseColor(line.substr(11), right);
	}
	return {left, right};
}
Color readcolor2() {
	Color c = {255, 255, 255, 255};
	std::ifstream f("set.txt");
	if (!f.is_open()) return c;
	std::string line;
	while (std::getline(f, line)) {
		if (line.rfind("textcolor:", 0) == 0) {
			ParseColor(line.substr(10), c);
			break;
		}
	}
	return c;
}
static void LoadEngineConfigFromSetFile() {
	std::ifstream f("set.txt");
	if (!f.is_open()) return;
	std::string line;
	while (std::getline(f, line)) {
		if (line.rfind("precision:", 0) == 0) {
			try {
				g_precision = std::clamp(std::stoi(line.substr(10)), 1, 50);
			} catch (...) {}
		} else if (line.rfind("tolerance:", 0) == 0) {
			try {
				g_error_tolerance = BigFloat(line.substr(10));
			} catch (...) {}
		}
	}
}

Color ParseLineColor(const std::string&) {
	return {128, 128, 128, 255};
}
std::string FormatColorStr(Color c) {
	return "{" + std::to_string(c.r) + "," + std::to_string(c.g) + "," + std::to_string(c.b) + "," + std::to_string(c.a) + "}";
}
bool inrec(Vector2 mouse, Rectangle rec) {
	return mouse.x >= rec.x && mouse.y >= rec.y && mouse.x <= rec.x + rec.width && mouse.y <= rec.y + rec.height;
}
struct CalcButton {
	std::string label;
	std::string text;
};
struct FontMonoSlider {
	Rectangle bounds;
	float value;
	bool isDragging;
};
struct RGBInputBox {
	Rectangle bounds;
	std::string text;
	bool isFocused;
	int maxValue;
};
bool AsyncLaunchCalculator(const std::string& commandLine) {
	STARTUPINFOA si;
	PROCESS_INFORMATION pi;
	ZeroMemory(&si, sizeof(si));
	si.cb = sizeof(si);
	ZeroMemory(&pi, sizeof(pi));
	std::vector<char> cmdBuffer(commandLine.begin(), commandLine.end());
	cmdBuffer.push_back('\0');
	if (!CreateProcessA(NULL, cmdBuffer.data(), NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) {
		DWORD err = GetLastError();
		TraceLog(LOG_ERROR, "CreateProcessA failed! Error code: %lu | Cmd: %s", err, commandLine.c_str());
		return false;
	}
	CloseHandle(pi.hProcess);
	CloseHandle(pi.hThread);
	return true;
}
bool verify_sha256(const std::string& filepath, const std::string& expected_hash) {
	try {
		std::string actual = sha256_file(filepath);
		std::string expected = expected_hash;
		expected.erase(std::remove_if(expected.begin(), expected.end(), [](char c) {
			return c == ' ' || c == '\t' || c == '\r' || c == '\n';
		}), expected.end());
		std::transform(expected.begin(), expected.end(), expected.begin(), ::tolower);
		std::transform(actual.begin(), actual.end(), actual.begin(), ::tolower);
		return actual == expected;
	} catch (...) {
		return false;
	}
}
std::atomic<bool> g_downloadFinished{false};
std::atomic<bool> g_downloadFailed{false};
std::atomic<unsigned long> g_downloadProgress{0};
std::atomic<unsigned long> g_downloadTotal{0};
std::atomic<bool> g_updateUserApproved{false};
bool DownloadFileWithProgress(const std::string& url, const std::string& savePath);
BigFloat NumericalDerivative(const std::string& expr, const BigFloat& x) {
	BigFloat h("1e-15");
	std::string x1 = (x + h).convert_to<std::string>();
	std::string x2 = (x - h).convert_to<std::string>();
	auto subst = [&](const std::string & tmpl, const std::string & xs) {
		std::string e = tmpl;
		size_t pos;
		while ((pos = e.find('x')) != std::string::npos) e.replace(pos, 1, "(" + xs + ")");
		return e;
	};
	Complex fx1 = calculator::parseComplex(calculator::calculate(subst(expr, x1)));
	Complex fx2 = calculator::parseComplex(calculator::calculate(subst(expr, x2)));
	return (to_real(fx1, "导数") - to_real(fx2, "导数")) / (BigFloat(2) * h);
}

BigFloat NumericalIntegral(const std::string& expr, const BigFloat& a, const BigFloat& b) {
	if (a == b) return BigFloat(0);
	int N = 1000;
	if (N % 2 != 0) N++;
	BigFloat h = (b - a) / BigFloat(N);
	BigFloat sum = BigFloat(0);
	auto eval = [&](const BigFloat & xVal) -> BigFloat {
		std::string xs = xVal.convert_to<std::string>();
		std::string e = expr;
		size_t pos;
		while ((pos = e.find('x')) != std::string::npos) e.replace(pos, 1, "(" + xs + ")");
		return to_real(calculator::parseComplex(calculator::calculate(e)), "积分");
	};
	sum += eval(a) + eval(b);
	for (int i = 1; i < N; ++i) {
		BigFloat x = a + h * BigFloat(i);
		sum += (i % 2 == 0 ? BigFloat(2) : BigFloat(4)) * eval(x);
	}
	return sum * h / BigFloat(3);
}
//bool isTestPassed(std::string_view expr, std::string_view expected) {
//	try {
//		std::string rawResult = calculator::calculate(expr);
//		if (rawResult == expected) return true;
//		Complex realVal = calculator::parseComplex(rawResult);
//		Complex expVal = calculator::parseComplex(std::string(expected));
//		return boost::multiprecision::abs(realVal.real() - expVal.real()) < g_error_tolerance &&
//		       boost::multiprecision::abs(realVal.imag() - expVal.imag()) < g_error_tolerance;
//	} catch (...) {
//		return false;
//	}
//}
//
//std::pair<std::string, std::string> test[34] = {
//	{"-abs(-5)", "-5"}, {"12837-835+937", "12939"}, {"-5", "-5"}, {"--5", "5"}, {"---5", "-5"},
//	{"3*-5", "-15"}, {"3--5", "8"}, {"5/(-2)", "-2.5"}, {"abs(-10)", "10"}, {"sqrt(abs(-16))", "4"},
//	{"i", "i"}, {"-i", "-i"}, {"--i", "i"}, {"i*i", "-1"}, {"(2+3i)+(1-2i)", "3+i"},
//	{"(5-2i)-(3+4i)", "2-6i"}, {"(2+3i)*(1-2i)", "8-i"}, {"(1+i)*(1-i)", "2"}, {"(1+2i)/(1+i)", "1.5+0.5i"},
//	{"5/(2i)", "-2.5i"}, {"(3+4i)*-2", "-6-8i"}, {"abs(-5)*-3i", "-15i"}, {"sqrt(-4)", "2i"}, {"sqrt(-1)", "i"},
//	{"i^2", "-1"}, {"i^3", "-i"}, {"i^4", "1"},
//	{"i^i", "0.20787957635076190854695561983497877003387784163177"},
//	{"exp(3.14159265358979323846264338327950288419716939937510*i)", "-1"},
//	{"abs(3+4i)", "5"}, {"-abs(-5i)", "-5"}, {"sin(i)", "1.17520119i"}, {"cos(i)", "1.54308063"}, {"sqrt(-3-4i)", "1+2i"}
//};
std::string gettime() {
	auto now = std::chrono::system_clock::now();
	std::time_t now_time = std::chrono::system_clock::to_time_t(now);
	std::tm local_tm{};
#if defined(_WIN32)
	localtime_s(&local_tm, &now_time);
#else
	localtime_r(&now_time, &local_tm);
#endif
	std::ostringstream oss;
	oss << std::put_time(&local_tm, "%Y-%m-%d %H:%M:%S");
	return oss.str();
}
const char* getLogLevelName(int logLevel) {
	switch (logLevel) {
		case LOG_TRACE:
			return "[TRACE]";
		case LOG_DEBUG:
			return "[DEBUG]";
		case LOG_INFO:
			return "[INFO]";
		case LOG_WARNING:
			return "[WARNING]";
		case LOG_ERROR:
			return "[ERROR]";
		case LOG_FATAL:
			return "[FATAL]";
		default:
			return "[UNKNOWN]";
	}
}
void trace(int logLevel, const char* text, va_list args) {
	std::ofstream of(".\\error.log", std::ios::app);
	if (!of.is_open()) return;
	char buffer[4096];
	vsnprintf(buffer, sizeof(buffer), text, args);
	of << '[' << gettime() << ']' << getLogLevelName(logLevel) << ' ' << buffer << std::endl;
}

int main(int argc, char* argv[]) {
	SetTraceLogLevel(LOG_ALL);
	SetTraceLogCallback(trace);
	LoadAllSounds();
	if (argc >= 3 && std::string_view(argv[1]) == "--API") {
		std::string expr = "";
		for (int i = 2; i < argc; ++i) {
			expr += argv[i];
		}
		try {
			std::cout << calculator::calculate(expr) << std::endl;
		} catch (...) {
			return 1;
		}
		return 0;
	}
	if (argc == 1) {
		if (!is_exist("./password.txt")) make_file("./password.txt");
		if (!is_exist("./set.txt")) {
			make_file("./set.txt");
			std::ofstream of("./set.txt");
			of << "autoupdate:false\n"
			   << "colorleft:{0,121,241,255}\n"
			   << "colorright:{135,60,190,255}\n"
			   << "textcolor:{38,38,38,255}\n"
			   << "lastautoupdate:19700101\n"
			   << "precision:12\n"
			   << "tolerance:1e-25";
		}
		AsyncLaunchCalculator("GUI.exe --password");
		return 0;
	}

	// ====================== --update ======================
	if (argc == 2 && std::string_view(argv[1]) == "--update") {
		InitWindow(500, 200, "正在更新...");
		SetTargetFPS(60);
		auto t = readcolor();
		auto c = readcolor2();
		g_downloadProgress = 0.0f;
		g_downloadFinished = false;
		g_downloadFailed = false;
		std::thread updateThread(DoRealUpdate);
		updateThread.detach();
		PlaySound(sndUpdateStart);
		while (!WindowShouldClose()) {
			BeginDrawing();
			ClearBackground(RAYWHITE);
			DrawRectangleGradientH(0, 0, GetScreenWidth(), GetScreenHeight(), t.first, t.second);
			if (g_downloadFailed) {
				DrawText("更新失败，请检查网络或配置", 50, 100, 20, RED);
				PlaySound(sndUpdateFail);
			} else if (g_downloadFinished) {
				DrawText("下载完成! 请在设置中确认安装。", 50, 100, 20, GREEN);
				PlaySound(sndUpdateSuccess);
			} else {
				float p = g_downloadProgress.load();
				DrawRectangle(50, 120, 400, 20, { c.r, c.g, c.b, 30 });
				DrawRectangle(50, 120, (int)(400 * p), 20, c);
				DrawText(TextFormat("%d%%", (int)(p * 100)), 230, 150, 20, c);
			}
			EndDrawing();
			if (g_downloadFailed || g_downloadFinished) {
				Sleep(2000);
				break;
			}
		}
		CloseWindow();
		return 0;
	}

	// ====================== --password ======================
	if (argc == 2 && std::string_view(argv[1]) == "--password") {
		InitWindow(800, 300, "输入密码");
		Image favicon = {FAVICON_DATA, FAVICON_WIDTH, FAVICON_HEIGHT, 1, FAVICON_FORMAT};
		SetWindowIcon(favicon);
		SetTargetFPS(60);
		std::string cd = " :*|,!密码正确将打开错误请重新输入在三秒后退出";
		int coun;
		int* ccd = LoadCodepoints(cd.c_str(), &coun);
		Font ft = LoadFontEx("font.ttf", 50, ccd, coun);
		auto t = readcolor();
		auto c = readcolor2();
		bool startr = false;
		int frame = 0;
		std::string password;
		std::string realp = "";
		bool writeFailed = false;

		std::ifstream iif("password.txt");
		if (!iif.is_open()) realp = "2675";
		else {
			read rd("./password.txt");
			realp = rd.cc1();
			write wr("./password.txt");
			if (!wr.cc2(realp)) {
				realp = "2675";
				writeFailed = true;
			}
		}
		iif.close();

		int countname = 0, errorTimer = 0;
		bool shouldExit = false;
		while (!WindowShouldClose()) {
			Vector2 mouse = GetMousePosition();
			if (inrec(mouse, {240, 70, 400, 50}) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) startr = true;
			if (errorTimer == 0 && startr) {
				if (IsKeyPressed(KEY_BACKSPACE) && !password.empty()) {
					password.pop_back();
					PlaySound(sndType);
				} else if (IsKeyPressed(KEY_ENTER)) {
					if (password == realp) {
						BeginDrawing();
						DrawRectangleGradientH(0, 0, 800, 300, t.first, t.second);
						DrawTextEx(ft, "密码正确! ", {250, 200}, 50, 1, GREEN);
						EndDrawing();
						PlaySound(sndCorrectPwd);
						bool c = AsyncLaunchCalculator("./GUI.exe --calc");
						if (!c) {
							TraceLog(LOG_ERROR, "Open calc branch failed.");
							while (!WindowShouldClose()) {
								BeginDrawing();
								DrawRectangleGradientH(0, 0, 800, 300, t.first, t.second);
								DrawTextEx(ft, "打开错误! ", {250, 200}, 50, 1, GREEN);
								EndDrawing();
							}
						}
						Sleep(300);
						UnloadFont(ft);
						UnloadCodepoints(ccd);
						CloseWindow();
						std::exit(0);
					} else {
						PlaySound(sndWrongPwd);
						if (countname >= 2) {
							shouldExit = true;
							errorTimer = 180;
						} else {
							countname++;
							errorTimer = 120;
						}
					}
				} else {
					int key = GetCharPressed();
					while (key > 0) {
						if ((key >= 32) && (key <= 127) && (password.length() < 12)) {
							password += (char)key;
							PlaySound(sndType);
						}
						key = GetCharPressed();
					}
				}
			}
			if (errorTimer > 0) {
				errorTimer--;
				if (errorTimer == 0) {
					if (shouldExit) {
						UnloadFont(ft);
						UnloadCodepoints(ccd);
						CloseWindow();
						std::exit(0);
					}
					password.clear();
				}
			}
			BeginDrawing();
			ClearBackground(RAYWHITE);
			DrawRectangleGradientH(0, 0, 800, 300, t.first, t.second);
			if (writeFailed) DrawTextEx(ft, "警告: 无法写入密码文件, 使用默认密码", {20, 10}, 18, 1, RED);
			DrawTextEx(ft, "输入密码: ", {55, 70}, 50, 1, c);
			DrawRectangleRounded({240, 70, 400, 50}, 0.2f, 4, WHITE);
			std::string starText(password.length(), '*');
			if (startr && errorTimer == 0 && frame < 30) starText += '|';
			if (startr && errorTimer == 0) DrawTextEx(ft, starText.c_str(), {255, 70}, 50, 1, c);
			if (errorTimer > 0) {
				if (shouldExit) DrawTextEx(ft, "密码错误, 将在三秒后退出", {120, 200}, 40, 1, RED);
				else DrawTextEx(ft, "密码错误! 请重新输入", {220, 200}, 40, 1, RED);
			}
			EndDrawing();
			frame = (frame + 1) % 60;
		}
		UnloadFont(ft);
		UnloadCodepoints(ccd);
		CloseWindow();
		return 0;
	}

	// ====================== --calc ======================
	if (argc == 2 && std::string_view(argv[1]) == "--calc") {
		LoadEngineConfigFromSetFile();

//		bool cancalcuatorpass = true;
//		const int nTest = (int)(sizeof(test) / sizeof(test[0]));
//		for (int i = 0; i < nTest; i++)
//			cancalcuatorpass &= isTestPassed(test[i].first, test[i].second);

		SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_HIGHDPI);
		InitWindow(800, 800, "高级计算器");
		SetTargetFPS(60);
		Image favicon = {FAVICON_DATA, FAVICON_WIDTH, FAVICON_HEIGHT, 1, FAVICON_FORMAT};
		SetWindowIcon(favicon);
		SetWindowMinSize(253, 400);
		auto t = readcolor();
		auto c = readcolor2();
		std::string cd = "123456789.ab自检<-失请检查 font.ttf / 依赖库是ABCDEFGHIJKLMNOPQRSTOVWXYZ	否完整败：计算引擎未通过内部测试cdefghijklmnopqrstuvwxyz()=+-*/^&|复制粘贴全选导出报表欢迎使用计算器请输入算式: 结果错误∫";
		int coun;
		int* ccd = LoadCodepoints(cd.c_str(), &coun);
		Font ft = LoadFontEx("font.ttf", 70, ccd, coun);
//
//		if (!cancalcuatorpass) {
//			while (!WindowShouldClose()) {
//				BeginDrawing();
//				ClearBackground(RAYWHITE);
//				DrawText("自检失败：计算引擎未通过内部测试", 80, 400, 28, RED);
//				DrawText("请检查 font.ttf / 依赖库是否完整", 80, 450, 22, DARKGRAY);
//				EndDrawing();
//			}
//			UnloadFont(ft);
//	     UnloadCodepoints(ccd); CloseWindow();
//			return 1;
//		}

		std::string currentInput = "";
		std::vector<std::string> historyLines;
		std::vector<std::string> historyInputs;

		std::ifstream historyFile("history.his");
		if (historyFile.is_open()) {
			std::string line;
			while (std::getline(historyFile, line)) {
				if (!line.empty()) {
					historyLines.push_back(line);
					if (line.rfind("算式: ", 0) == 0)
						historyInputs.push_back(line.substr(7));
				}
			}
			historyFile.close();
		}
		if (historyLines.empty()) historyLines.push_back("欢迎使用计算器! ");

		int historyIndex = -1;
		std::string tempInput = "";
		std::vector<CalcButton> buttons = {
			{"sin", "sin("}, {"cos", "cos("}, {"tan", "tan("}, {"^", "^"}, {"AC", "CLEAR"},
			{"7", "7"}, {"8", "8"}, {"9", "9"}, {"/", "/"}, {"(", "("},
			{"4", "4"}, {"5", "5"}, {"6", "6"}, {"*", "*"}, {")", ")"},
			{"1", "1"}, {"2", "2"}, {"3", "3"}, {"-", "-"}, {"sqrt", "sqrt("},
			{"0", "0"}, {".", "."}, {"abs", "abs("}, {"+", "+"}, {"=", "EVAL"}
		};
		float scrollY = -9999;
		bool showMenu = false;
		Vector2 menuPos = {0, 0};
		static float angleGear = 0.0f;
		static float anglePlot = 0.0f;

		while (!WindowShouldClose()) {
			float W = (float)GetScreenWidth(), H = (float)GetScreenHeight();
			Vector2 mouse = GetMousePosition();
			Rectangle viewArea = { W * 0.05f, H * 0.12f, W * 0.90f, H * 0.36f };
			float gridStartX = W * 0.05f, gridStartY = H * 0.52f;
			float gridTotalWidth = W * 0.90f, gridTotalHeight = H * 0.33f;
			float spacingX = W * 0.01f, spacingY = H * 0.01f;
			float btnWidth = (gridTotalWidth - (4 * spacingX)) / 5.0f;
			float btnHeight = (gridTotalHeight - (4 * spacingY)) / 4.0f;
			float fontSize = std::max(18.0f, 40.0f * (W / 1000.0f + H / 1000.0f) / 2.0f);
			float lineGap = fontSize * 1.15f;

			if (IsKeyPressed(KEY_UP)) {
				if (!historyInputs.empty()) {
					if (historyIndex == -1) tempInput = currentInput;
					if (historyIndex < (int)historyInputs.size() - 1) {
						historyIndex++;
						currentInput = historyInputs[historyInputs.size() - 1 - historyIndex];
					}
				}
			} else if (IsKeyPressed(KEY_DOWN)) {
				if (historyIndex > -1) {
					historyIndex--;
					if (historyIndex == -1) currentInput = tempInput;
					else currentInput = historyInputs[historyInputs.size() - 1 - historyIndex];
				}
			}
			int key = GetCharPressed();
			while (key > 0) {
				if ((key >= 32) && (key <= 127) && currentInput.length() < 500) {
					currentInput += (char)key;
					historyIndex = -1;
					PlaySound(sndType);
				}
				key = GetCharPressed();
			}
			if (IsKeyPressed(KEY_BACKSPACE) && !currentInput.empty()) {
				currentInput.pop_back();
				historyIndex = -1;
				PlaySound(sndType);
			}
			if (IsKeyPressed(KEY_ENTER)) {
				if (!currentInput.empty()) {
					historyLines.push_back("算式: " + currentInput);
					historyInputs.push_back(currentInput);
					try {
						historyLines.push_back("结果: " + calculator::calculate(currentInput));
						PlaySound(sndEqual);
					} catch (const std::exception& e) {
						historyLines.push_back("错误: " + std::string(e.what()));
						PlaySound(sndError);
					}
					currentInput = "";
					historyIndex = -1;
					scrollY = -9999;
				}
			}
			for (size_t i = 0; i < buttons.size(); i++) {
				Rectangle bRec = { gridStartX + (i % 5)* (btnWidth + spacingX),
				                   gridStartY + (i / 5)* (btnHeight + spacingY),
				                   btnWidth, btnHeight
				                 };
				if (inrec(mouse, bRec) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
					PlaySound(sndClick);
					if (buttons[i].text == "CLEAR") {
						currentInput = "";
						historyIndex = -1;
					} else if (buttons[i].text == "EVAL") {
						if (!currentInput.empty()) {
							historyLines.push_back("算式: " + currentInput);
							historyInputs.push_back(currentInput);
							try {
								historyLines.push_back("结果: " + calculator::calculate(currentInput));
								PlaySound(sndEqual);
							} catch (const std::exception& e) {
								historyLines.push_back("错误: " + std::string(e.what()));
								PlaySound(sndError);
							}
							currentInput = "";
							historyIndex = -1;
							scrollY = -9999;
						}
					} else if (currentInput.length() < 500) {
						currentInput += buttons[i].text;
						historyIndex = -1;
					}
				}
			}
			if (inrec(mouse, viewArea) && IsMouseButtonPressed(MOUSE_BUTTON_RIGHT)) {
				showMenu = true;
				menuPos = mouse;
			}
			if (showMenu && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
				if (inrec(mouse, {menuPos.x, menuPos.y, 100, 30})) SetClipboardText(currentInput.c_str());
				else if (inrec(mouse, {menuPos.x, menuPos.y + 30, 100, 30})) currentInput += GetClipboardText();
				else if (inrec(mouse, {menuPos.x, menuPos.y + 60, 100, 30})) currentInput = "";
				showMenu = false;
			}
			if (inrec(mouse, viewArea) && GetMouseWheelMove() != 0) {
				scrollY += GetMouseWheelMove() * lineGap;
				float maxScroll = viewArea.height - (historyLines.size() + 1) * lineGap;
				scrollY = std::max(std::min(scrollY, 0.0f), maxScroll);
			}

			BeginDrawing();
			ClearBackground(RAYWHITE);
			DrawRectangleGradientH(0, 0, (int)W, (int)H, t.first, t.second);
			Vector2 titleSize = MeasureTextEx(ft, "计算器", fontSize * 1.5f, 1);
			DrawTextEx(ft, "计算器", { W * 0.5f - titleSize.x * 0.5f, H * 0.03f }, fontSize * 1.5f, 1, c);

			Vector2 pGear = { W - 35.0f, 35.0f };
			Vector2 pPlot = { W - 95.0f, 35.0f };
			Vector2 pMath = { W - 155.0f, 35.0f };
			Color iconBg = { 0, 102, 204, 255 };

			if (inrec(mouse, {pGear.x - 25, pGear.y - 25, 50, 50})) {
				angleGear += 1.5f;
				if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
					PlaySound(sndWindowOpen);
					AsyncLaunchCalculator("GUI.exe --settings");
				}
			}
			for (int i = 0; i < 6; i++) {
				float r = (angleGear + i * 60.0f) * DEG2RAD;
				DrawCircleV({pGear.x + 17.5f * cosf(r), pGear.y + 17.5f * sinf(r)}, 7.0f, GRAY);
			}
			DrawCircleV(pGear, 18.0f, GRAY);
			DrawCircleV(pGear, 12.0f, WHITE);
			DrawCircleV(pGear, 7.5f, iconBg);

			if (inrec(mouse, {pPlot.x - 25, pPlot.y - 25, 50, 50})) {
				anglePlot += 0.05f;
				if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
					PlaySound(sndWindowOpen);
					AsyncLaunchCalculator("GUI.exe --plot");
				}
			}
			DrawCircleV(pPlot, 18.0f, GRAY);
			DrawCircleV(pPlot, 12.0f, WHITE);
			DrawLineEx({pPlot.x - 9, pPlot.y + 6}, {pPlot.x + 9, pPlot.y + 6}, 1.5f, iconBg);
			DrawLineEx({pPlot.x - 6, pPlot.y + 9}, {pPlot.x - 6, pPlot.y - 9}, 1.5f, iconBg);
			for (int i = -6; i <= 6; i++) {
				float x1 = pPlot.x + i;
				float y1 = pPlot.y + 3 - sinf(x1 * 0.8f + anglePlot) * 4.0f;
				DrawCircleV({x1, y1}, 1.2f, RED);
			}

			if (inrec(mouse, {pMath.x - 25, pMath.y - 25, 50, 50})) {
				if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
					PlaySound(sndWindowOpen);
					AsyncLaunchCalculator("GUI.exe --math");
				}
			}
			DrawCircleV(pMath, 18.0f, GRAY);
			DrawCircleV(pMath, 12.0f, WHITE);
			Vector2 mathTextSize = MeasureTextEx(ft, "∫f", fontSize * 0.45f, 1);
			DrawTextEx(ft, "∫f", { pMath.x - mathTextSize.x / 2.0f, pMath.y - mathTextSize.y / 2.0f },
			           fontSize * 0.45f, 1, iconBg);

			BeginScissorMode((int)viewArea.x, (int)viewArea.y, (int)viewArea.width, (int)viewArea.height);
			float cLY = viewArea.y + scrollY;
			for (const auto& line : historyLines) {
				if (cLY >= viewArea.y - lineGap && cLY <= viewArea.y + viewArea.height) {
					DrawTextEx(ft, line.c_str(), { viewArea.x, cLY }, fontSize, 1,
					           (line.rfind("结果:", 0) == 0) ? YELLOW : c);
				}
				cLY += lineGap;
			}
			if (cLY >= viewArea.y - lineGap && cLY <= viewArea.y + viewArea.height) {
				std::string inTxt = "请输入算式: " + currentInput;
				DrawTextEx(ft, inTxt.c_str(), { viewArea.x, cLY }, fontSize, 1, c);
			}
			EndScissorMode();
			DrawRectangleLinesEx({ viewArea.x - 5, viewArea.y - 5,
			                       viewArea.width + 10, viewArea.height + 10 }, 1, { c.r, c.g, c.b, 50 });

			for (size_t i = 0; i < buttons.size(); i++) {
				Rectangle bRec = { gridStartX + (i % 5)* (btnWidth + spacingX),
				                   gridStartY + (i / 5)* (btnHeight + spacingY),
				                   btnWidth, btnHeight
				                 };
				bool isH = inrec(mouse, bRec);
				Color bCol = (buttons[i].label == "AC") ? (isH ? RED : Color{230, 60, 60, 220})
				             : ((buttons[i].label == "=") ? (isH ? YELLOW : Color{255, 200, 0, 220})
				                : (isH ? Color{c.r, c.g, c.b, 70} : Color{c.r, c.g, c.b, 30}));
				DrawRectangleRounded(bRec, 0.2f, 4, bCol);
				DrawRectangleRoundedLines(bRec, 0.2f, 4, { c.r, c.g, c.b, 80 });
				Vector2 lSz = MeasureTextEx(ft, buttons[i].label.c_str(), fontSize * 0.75f, 1);
				DrawTextEx(ft, buttons[i].label.c_str(),
				{ bRec.x + (bRec.width - lSz.x) / 2.0f, bRec.y + (bRec.height - lSz.y) / 2.0f },
				fontSize * 0.75f, 1, c);
			}

			if (showMenu) {
				DrawRectangle(menuPos.x, menuPos.y, 100, 90, { t.second.r, t.second.g, t.second.b, 245 });
				DrawRectangleLinesEx({ menuPos.x, menuPos.y, 100, 90 }, 1, GRAY);
				DrawText("复制", menuPos.x + 10, menuPos.y + 5, 16, c);
				DrawText("粘贴", menuPos.x + 10, menuPos.y + 35, 16, c);
				DrawText("清空", menuPos.x + 10, menuPos.y + 65, 16, c);
			}
			EndDrawing();
		}

		std::ofstream historyFileOut("history.his");
		if (historyFileOut.is_open()) {
			for (const auto& line : historyLines) historyFileOut << line << "\n";
			historyFileOut.close();
		}
		UnloadFont(ft);
		UnloadCodepoints(ccd);
		CloseWindow();
		return 0;
	}

	// ====================== --plot ======================
	if (argc == 2 && std::string_view(argv[1]) == "--plot") {
		LoadEngineConfigFromSetFile();
		SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_HIGHDPI);
		InitWindow(1000, 800, "函数图像绘制 (参数方程)");
		SetTargetFPS(60);
		Image favicon = {FAVICON_DATA, FAVICON_WIDTH, FAVICON_HEIGHT, 1, FAVICON_FORMAT};
		SetWindowIcon(favicon);
		SetWindowMinSize(600, 500);
		auto t = readcolor();
		auto c = readcolor2();
		std::string cd = "123456789.abcdefghijklmnopqrstuvwxyz()=+-*/^&|X=f(t): Y=g(t): 范围: 绘制清空错误导出";
		int coun;
		int* ccd = LoadCodepoints(cd.c_str(), &coun);
		Font ft = LoadFontEx("font.ttf", 50, ccd, coun);

		std::string inputX = "cos(t) * 5";
		std::string inputY = "sin(t) * 5";
		std::string inputMin = "-10";
		std::string inputMax = "10";
		int activeBox = 0;
		std::vector<Vector2> points;
		Camera2D camera = { 0 };
		camera.offset = { GetScreenWidth() / 2.0f, GetScreenHeight() / 2.0f };
		camera.zoom = 30.0f;

		auto PlotFunction = [&]() {
			points.clear();
			try {
				BigFloat tMin(inputMin), tMax(inputMax);
				int steps = 2000;
				BigFloat dt = (tMax - tMin) / BigFloat(steps);
				for (int i = 0; i <= steps; i++) {
					BigFloat t = tMin + dt * BigFloat(i);
					std::string strT = t.convert_to<std::string>();
					auto subst = [&](std::string e) {
						size_t pos;
						while ((pos = e.find('t')) != std::string::npos)
							e.replace(pos, 1, "(" + strT + ")");
						return e;
					};
					try {
						Complex cx = calculator::parseComplex(calculator::calculate(subst(inputX)));
						Complex cy = calculator::parseComplex(calculator::calculate(subst(inputY)));
						if (boost::multiprecision::abs(cx.imag()) > g_error_tolerance) continue;
						if (boost::multiprecision::abs(cy.imag()) > g_error_tolerance) continue;
						float x = cx.real().convert_to<float>();
						float y = cy.real().convert_to<float>();
						if (!std::isfinite(x) || !std::isfinite(y)) continue;
						points.push_back({ x, -y });
					} catch (...) {
						continue;
					}
				}
			} catch (...) {}
		};

		PlotFunction();
		int lastW = GetScreenWidth(), lastH = GetScreenHeight();

		while (!WindowShouldClose()) {
			float W = (float)GetScreenWidth(), H = (float)GetScreenHeight();
			Vector2 mouse = GetMousePosition();
			float fontSize = std::max(18.0f, 30.0f * (W / 1000.0f + H / 1000.0f) / 2.0f);

			if (GetScreenWidth() != lastW || GetScreenHeight() != lastH) {
				lastW = GetScreenWidth();
				lastH = GetScreenHeight();
				camera.offset = { lastW / 2.0f, lastH / 2.0f };
			}

			if (IsMouseButtonDown(MOUSE_BUTTON_RIGHT)) {
				Vector2 delta = GetMouseDelta();
				camera.target.x -= delta.x / camera.zoom;
				camera.target.y -= delta.y / camera.zoom;
			}
			float wheel = GetMouseWheelMove();
			if (wheel != 0) {
				Vector2 mouseWorldPos = GetScreenToWorld2D(mouse, camera);
				camera.offset = mouse;
				camera.target = mouseWorldPos;
				camera.zoom += wheel * 0.1f * camera.zoom;
				if (camera.zoom < 0.1f) camera.zoom = 0.1f;
				if (camera.zoom > 1000.0f) camera.zoom = 1000.0f;
			}

			Rectangle boxX = { W * 0.05f, H * 0.05f, W * 0.25f, 40 };
			Rectangle boxY = { W * 0.35f, H * 0.05f, W * 0.25f, 40 };
			Rectangle boxMin = { W * 0.05f, H * 0.12f, W * 0.15f, 40 };
			Rectangle boxMax = { W * 0.22f, H * 0.12f, W * 0.15f, 40 };
			Rectangle btnDraw = { W * 0.40f, H * 0.12f, W * 0.10f, 40 };
			Rectangle btnClear = { W * 0.52f, H * 0.12f, W * 0.10f, 40 };
			Rectangle btnExport = { W * 0.64f, H * 0.12f, W * 0.10f, 40 };

			if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
				activeBox = 0;
				if (inrec(mouse, boxX)) activeBox = 1;
				else if (inrec(mouse, boxY)) activeBox = 2;
				else if (inrec(mouse, boxMin)) activeBox = 3;
				else if (inrec(mouse, boxMax)) activeBox = 4;
			}

			int key = GetCharPressed();
			while (key > 0) {
				if ((key >= 32) && (key <= 126)) {
					if (activeBox == 1 && inputX.length() < 100) inputX += (char)key;
					if (activeBox == 2 && inputY.length() < 100) inputY += (char)key;
					if (activeBox == 3 && (isdigit(key) || key == '-' || key == '.') && inputMin.length() < 10) inputMin += (char)key;
					if (activeBox == 4 && (isdigit(key) || key == '-' || key == '.') && inputMax.length() < 10) inputMax += (char)key;
				}
				key = GetCharPressed();
			}
			if (IsKeyPressed(KEY_BACKSPACE)) {
				if (activeBox == 1 && !inputX.empty()) inputX.pop_back();
				if (activeBox == 2 && !inputY.empty()) inputY.pop_back();
				if (activeBox == 3 && !inputMin.empty()) inputMin.pop_back();
				if (activeBox == 4 && !inputMax.empty()) inputMax.pop_back();
			}

			bool doExport = false;
			if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && inrec(mouse, btnDraw)) PlotFunction();
			if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && inrec(mouse, btnClear)) points.clear();
			if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && inrec(mouse, btnExport)) doExport = true;

			BeginDrawing();
			ClearBackground(RAYWHITE);
			DrawRectangleGradientH(0, 0, (int)W, (int)H, t.first, t.second);

			BeginMode2D(camera);
			DrawLine(-1000, 0, 1000, 0, Fade(GRAY, 0.5f));
			DrawLine(0, -1000, 0, 1000, Fade(GRAY, 0.5f));
			for (int i = -1000; i <= 1000; i += 10) {
				DrawLine(i, -1000, i, 1000, Fade(LIGHTGRAY, 0.2f));
				DrawLine(-1000, i, 1000, i, Fade(LIGHTGRAY, 0.2f));
			}
			if (points.size() > 1) {
				for (size_t i = 0; i < points.size() - 1; i++)
					DrawLineEx(points[i], points[i + 1], 2.0f / camera.zoom, c);
			}
			EndMode2D();

			DrawRectangleRounded({0, 0, W, H * 0.18f}, 0.05f, 4, { t.second.r, t.second.g, t.second.b, 200 });
			DrawTextEx(ft, "X = f(t):", { boxX.x, boxX.y - 25 }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded(boxX, 0.2f, 4, activeBox == 1 ? Color{c.r, c.g, c.b, 70} : Color{c.r, c.g, c.b, 30});
			DrawTextEx(ft, inputX.c_str(), { boxX.x + 10, boxX.y + 5 }, fontSize * 0.8f, 1, c);

			DrawTextEx(ft, "Y = g(t):", { boxY.x, boxY.y - 25 }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded(boxY, 0.2f, 4, activeBox == 2 ? Color{c.r, c.g, c.b, 70} : Color{c.r, c.g, c.b, 30});
			DrawTextEx(ft, inputY.c_str(), { boxY.x + 10, boxY.y + 5 }, fontSize * 0.8f, 1, c);

			DrawTextEx(ft, "t 范围:", { boxMin.x, boxMin.y - 25 }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded(boxMin, 0.2f, 4, activeBox == 3 ? Color{c.r, c.g, c.b, 70} : Color{c.r, c.g, c.b, 30});
			DrawTextEx(ft, inputMin.c_str(), { boxMin.x + 10, boxMin.y + 5 }, fontSize * 0.8f, 1, c);
			DrawTextEx(ft, "~", { boxMin.x + boxMin.width + 5, boxMin.y + 5 }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded(boxMax, 0.2f, 4, activeBox == 4 ? Color{c.r, c.g, c.b, 70} : Color{c.r, c.g, c.b, 30});
			DrawTextEx(ft, inputMax.c_str(), { boxMax.x + 10, boxMax.y + 5 }, fontSize * 0.8f, 1, c);

			DrawRectangleRounded(btnDraw, 0.2f, 4, Color{c.r, c.g, c.b, 50});
			DrawTextEx(ft, "绘制", { btnDraw.x + 15, btnDraw.y + 5 }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded(btnClear, 0.2f, 4, Color{c.r, c.g, c.b, 50});
			DrawTextEx(ft, "清空", { btnClear.x + 15, btnClear.y + 5 }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded(btnExport, 0.2f, 4, Color{c.r, c.g, c.b, 50});
			DrawTextEx(ft, "导出", { btnExport.x + 15, btnExport.y + 5 }, fontSize * 0.8f, 1, c);
			DrawTextEx(ft, "右键拖拽平移 | 滚轮缩放", { W * 0.05f, H * 0.95f }, fontSize * 0.6f, 1, GRAY);
			EndDrawing();

			if (doExport) {
				std::time_t now = std::time(nullptr);
				std::tm* local_tm = std::localtime(&now);
				std::ostringstream oss;
				oss << "plot_export_" << std::put_time(local_tm, "%Y%m%d_%H%M%S") << ".png";
				std::string filename = oss.str();
				TakeScreenshot(filename.c_str());
				std::cout << "图像已导出至: " << filename << std::endl;
			}
		}
		UnloadFont(ft);
		UnloadCodepoints(ccd);
		CloseWindow();
		return 0;
	}

	// ====================== --math ======================
	if (argc == 2 && std::string_view(argv[1]) == "--math") {
		LoadEngineConfigFromSetFile();
		SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_HIGHDPI);
		InitWindow(800, 600, "数值微积分");
		SetTargetFPS(60);
		Image favicon = {FAVICON_DATA, FAVICON_WIDTH, FAVICON_HEIGHT, 1, FAVICON_FORMAT};
		SetWindowIcon(favicon);
		auto t = readcolor();
		auto c = readcolor2();
		std::string cd = "123456789.abcdefghijklmnopqrstuvwxyz()=+-*/^&|函数 f(x): 下限: 上限: 求导结果: 积分结果: 计算求导计算积分错误";
		int coun;
		int* ccd = LoadCodepoints(cd.c_str(), &coun);
		Font ft = LoadFontEx("font.ttf", 50, ccd, coun);

		std::string inputExpr = "sin(x) + x^2";
		std::string inputA = "0";
		std::string inputB = "3.14";
		int activeBox = 0;
		std::string resDeriv = "";
		std::string resInteg = "";

		while (!WindowShouldClose()) {
			float W = (float)GetScreenWidth(), H = (float)GetScreenHeight();
			Vector2 mouse = GetMousePosition();
			float fontSize = std::max(18.0f, 40.0f * (W / 1000.0f + H / 1000.0f) / 2.0f);

			Rectangle boxExpr = { W * 0.05f, H * 0.15f, W * 0.90f, H * 0.08f };
			Rectangle boxA = { W * 0.05f, H * 0.30f, W * 0.30f, H * 0.08f };
			Rectangle boxB = { W * 0.40f, H * 0.30f, W * 0.30f, H * 0.08f };
			Rectangle btnDeriv = { W * 0.05f, H * 0.45f, W * 0.40f, H * 0.08f };
			Rectangle btnInteg = { W * 0.55f, H * 0.45f, W * 0.40f, H * 0.08f };

			if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
				activeBox = 0;
				if (inrec(mouse, boxExpr)) activeBox = 1;
				else if (inrec(mouse, boxA)) activeBox = 2;
				else if (inrec(mouse, boxB)) activeBox = 3;
			}

			int key = GetCharPressed();
			while (key > 0) {
				if ((key >= 32) && (key <= 126)) {
					if (activeBox == 1 && inputExpr.length() < 100) inputExpr += (char)key;
					if (activeBox == 2 && (isdigit(key) || key == '-' || key == '.') && inputA.length() < 10) inputA += (char)key;
					if (activeBox == 3 && (isdigit(key) || key == '-' || key == '.') && inputB.length() < 10) inputB += (char)key;
					PlaySound(sndType);
				}
				key = GetCharPressed();
			}
			if (IsKeyPressed(KEY_BACKSPACE)) {
				if (activeBox == 1 && !inputExpr.empty()) inputExpr.pop_back();
				if (activeBox == 2 && !inputA.empty()) inputA.pop_back();
				if (activeBox == 3 && !inputB.empty()) inputB.pop_back();
				PlaySound(sndType);
			}

			if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && inrec(mouse, btnDeriv)) {
				PlaySound(sndClick);
				try {
					BigFloat d = NumericalDerivative(inputExpr, BigFloat("1.0"));
					resDeriv = d.convert_to<std::string>();
				} catch (const std::exception& e) {
					resDeriv = std::string("错误: ") + e.what();
					PlaySound(sndError);
				}
			}

			if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && inrec(mouse, btnInteg)) {
				PlaySound(sndClick);
				try {
					BigFloat i = NumericalIntegral(inputExpr, BigFloat(inputA), BigFloat(inputB));
					resInteg = i.convert_to<std::string>();
				} catch (const std::exception& e) {
					resInteg = std::string("错误: ") + e.what();
					PlaySound(sndError);
				}
			}

			BeginDrawing();
			ClearBackground(RAYWHITE);
			DrawRectangleGradientH(0, 0, (int)W, (int)H, t.first, t.second);

			DrawTextEx(ft, "数值微积分 (支持 x 作为变量)", { W * 0.05f, H * 0.05f }, fontSize * 1.2f, 1, c);
			DrawTextEx(ft, "函数 f(x):", { boxExpr.x, boxExpr.y - 30 }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded(boxExpr, 0.2f, 4, activeBox == 1 ? Color{c.r, c.g, c.b, 70} : Color{c.r, c.g, c.b, 30});
			DrawTextEx(ft, inputExpr.c_str(), { boxExpr.x + 10, boxExpr.y + 10 }, fontSize * 0.8f, 1, c);

			DrawTextEx(ft, "积分下限 (a):", { boxA.x, boxA.y - 30 }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded(boxA, 0.2f, 4, activeBox == 2 ? Color{c.r, c.g, c.b, 70} : Color{c.r, c.g, c.b, 30});
			DrawTextEx(ft, inputA.c_str(), { boxA.x + 10, boxA.y + 10 }, fontSize * 0.8f, 1, c);

			DrawTextEx(ft, "积分上限 (b):", { boxB.x, boxB.y - 30 }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded(boxB, 0.2f, 4, activeBox == 3 ? Color{c.r, c.g, c.b, 70} : Color{c.r, c.g, c.b, 30});
			DrawTextEx(ft, inputB.c_str(), { boxB.x + 10, boxB.y + 10 }, fontSize * 0.8f, 1, c);

			DrawRectangleRounded(btnDeriv, 0.2f, 4, Color{c.r, c.g, c.b, 50});
			DrawTextEx(ft, "计算求导 (x=1.0)", { btnDeriv.x + 20, btnDeriv.y + 10 }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded(btnInteg, 0.2f, 4, Color{c.r, c.g, c.b, 50});
			DrawTextEx(ft, "计算积分", { btnInteg.x + 20, btnInteg.y + 10 }, fontSize * 0.8f, 1, c);

			if (!resDeriv.empty()) {
				DrawTextEx(ft, "求导结果:", { W * 0.05f, H * 0.65f }, fontSize, 1, GREEN);
				DrawTextEx(ft, resDeriv.substr(0, 30).c_str(), { W * 0.35f, H * 0.65f }, fontSize, 1, GREEN);
			}
			if (!resInteg.empty()) {
				DrawTextEx(ft, "积分结果:", { W * 0.05f, H * 0.75f }, fontSize, 1, YELLOW);
				DrawTextEx(ft, resInteg.substr(0, 30).c_str(), { W * 0.35f, H * 0.75f }, fontSize, 1, YELLOW);
			}
			EndDrawing();
		}
		UnloadFont(ft);
		UnloadCodepoints(ccd);
		CloseWindow();
		return 0;
	}

	// ====================== --settings ======================
	if (argc == 2 && std::string_view(argv[1]) == "--settings") {
		LoadEngineConfigFromSetFile();
		SetConfigFlags(FLAG_WINDOW_RESIZABLE | FLAG_WINDOW_HIGHDPI);
		InitWindow(1000, 1000, "主题与安全设置");
		SetTargetFPS(60);
		Image favicon = {FAVICON_DATA, FAVICON_WIDTH, FAVICON_HEIGHT, 1, FAVICON_FORMAT};
		SetWindowIcon(favicon);
		SetWindowMinSize(800, 600);
		auto t = readcolor();
		auto c = readcolor2();
		std::string cd = "123456789.abcdefghijklmnopqrstuvwxyz()=+-*/^&|RB修改密码旧新确认保存自动更新精度误差";
		int coun;
		int* ccd = LoadCodepoints(cd.c_str(), &coun);
		Font ft = LoadFontEx("font.ttf", 70, ccd, coun);

		std::string oldPwd = "", newPwd = "", confirmPwd = "";
		std::string precisionStr = std::to_string(g_precision);
		std::string tolStr = g_error_tolerance.convert_to<std::string>();
		int activeBox = 0;
		bool autoUpdate = false;
		std::string toastText = "";
		float toastTimer = 0.0f;
		bool isChecking = false;
		float updateProg = 0.0f;

		enum class UpdateStage { Idle, Downloading, WaitingConfirm, Done, Failed };
		UpdateStage updStage = UpdateStage::Idle;

		std::ifstream inF("set.txt");
		std::string line;
		while (std::getline(inF, line)) {
			if (line == "autoupdate:true") autoUpdate = true;
		}
		inF.close();

		while (!WindowShouldClose()) {
			float W = (float)GetScreenWidth(), H = (float)GetScreenHeight();
			Vector2 mouse = GetMousePosition();
			float fontSize = std::max(18.0f, 40.0f * (W / 1000.0f + H / 1000.0f) / 2.0f);
			Rectangle leftArea = { W * 0.05f, H * 0.30f, W * 0.43f, H * 0.55f };
			Rectangle rightArea = { W * 0.52f, H * 0.30f, W * 0.43f, H * 0.55f };
			Rectangle saveBtn = { W * 0.35f, H * 0.88f, W * 0.30f, H * 0.08f };
			Rectangle checkBtn = { rightArea.x + W * 0.10f, rightArea.y + H * 0.65f, W * 0.30f, H * 0.06f };

			if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
				activeBox = 0;
				if (inrec(mouse, {rightArea.x + W * 0.10f, rightArea.y + H * 0.05f, W * 0.30f, H * 0.06f})) activeBox = 1;
				else if (inrec(mouse, {rightArea.x + W * 0.10f, rightArea.y + H * 0.15f, W * 0.30f, H * 0.06f})) activeBox = 2;
				else if (inrec(mouse, {rightArea.x + W * 0.10f, rightArea.y + H * 0.25f, W * 0.30f, H * 0.06f})) activeBox = 3;
				else if (inrec(mouse, {rightArea.x + W * 0.10f, rightArea.y + H * 0.48f, W * 0.12f, H * 0.06f})) activeBox = 4;
				else if (inrec(mouse, {rightArea.x + W * 0.24f, rightArea.y + H * 0.48f, W * 0.12f, H * 0.06f})) activeBox = 5;
				if (inrec(mouse, {rightArea.x + W * 0.10f, rightArea.y + H * 0.38f, W * 0.06f, W * 0.03f})) {
					autoUpdate = !autoUpdate;
					if (autoUpdate) PlaySound(sndToggleOn);
					else PlaySound(sndToggleOff);
				}
			}

			int key = GetCharPressed();
			while (key > 0) {
				if ((key >= 32) && (key <= 126)) {
					if (activeBox == 1 && oldPwd.length() < 12) oldPwd += (char)key;
					if (activeBox == 2 && newPwd.length() < 12) newPwd += (char)key;
					if (activeBox == 3 && confirmPwd.length() < 12) confirmPwd += (char)key;
					if (activeBox == 4 && isdigit(key) && precisionStr.length() < 3) precisionStr += (char)key;
					if (activeBox == 5 && (isdigit(key) || key == 'e' || key == 'E' || key == '.' || key == '-' || key == '+') && tolStr.length() < 10) tolStr += (char)key;
					PlaySound(sndType);
				}
				key = GetCharPressed();
			}
			if (IsKeyPressed(KEY_BACKSPACE)) {
				if (activeBox == 1 && !oldPwd.empty()) oldPwd.pop_back();
				if (activeBox == 2 && !newPwd.empty()) newPwd.pop_back();
				if (activeBox == 3 && !confirmPwd.empty()) confirmPwd.pop_back();
				if (activeBox == 4 && !precisionStr.empty()) precisionStr.pop_back();
				if (activeBox == 5 && !tolStr.empty()) tolStr.pop_back();
				PlaySound(sndType);
			}

			if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && inrec(mouse, saveBtn)) {
				PlaySound(sndClick);
				if (!precisionStr.empty()) {
					try {
						g_precision = std::clamp(std::stoi(precisionStr), 1, 50);
					} catch (...) {
						g_precision = 12;
					}
				}
				if (!tolStr.empty()) {
					try {
						BigFloat tt(tolStr);
						if (tt > 0) g_error_tolerance = tt;
					} catch (...) {}
				}
				std::ofstream of("set.txt");
				if (of.is_open()) {
					of << "autoupdate:" << (autoUpdate ? "true" : "false") << "\n"
					   << "colorleft:" << FormatColorStr(t.first) << "\n"
					   << "colorright:" << FormatColorStr(t.second) << "\n"
					   << "textcolor:" << FormatColorStr(c) << "\n"
					   << "precision:" << g_precision << "\n"
					   << "tolerance:" << g_error_tolerance;
					of.close();
					toastText = "保存成功!";
					toastTimer = 2.0f;
					PlaySound(sndUpdateSuccess);
				} else {
					toastText = "保存失败!";
					toastTimer = 2.0f;
					PlaySound(sndError);
				}
			}

			if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && inrec(mouse, {rightArea.x + W * 0.10f, rightArea.y + H * 0.30f, W * 0.30f, H * 0.05f})) {
				PlaySound(sndClick);
				read rd("./password.txt");
				std::string curr = rd.cc1();
				if (oldPwd != curr) {
					toastText = "旧密码错误!";
					toastTimer = 2.0f;
					PlaySound(sndWrongPwd);
				} else if (newPwd.empty()) {
					toastText = "新密码为空!";
					toastTimer = 2.0f;
					PlaySound(sndError);
				} else if (newPwd != confirmPwd) {
					toastText = "密码不一致!";
					toastTimer = 2.0f;
					PlaySound(sndError);
				} else {
					write wr("./password.txt");
					if (wr.cc2(newPwd)) {
						toastText = "密码已修改!";
						toastTimer = 2.0f;
						PlaySound(sndCorrectPwd);
						oldPwd = newPwd = confirmPwd = "";
					} else {
						toastText = "写入失败!";
						toastTimer = 2.0f;
						PlaySound(sndError);
					}
				}
			}

			if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT) && inrec(mouse, checkBtn)
			    && updStage == UpdateStage::Idle) {
				updStage = UpdateStage::Downloading;
				g_downloadProgress = 0;
				g_downloadFinished = false;
				g_downloadFailed = false;
				g_updateUserApproved = false;
				PlaySound(sndUpdateStart);
				std::thread(DoRealUpdate).detach();
			}
			if (updStage == UpdateStage::Downloading) {
				updateProg = g_downloadProgress.load();
				if (g_downloadFinished) updStage = UpdateStage::WaitingConfirm;
				else if (g_downloadFailed) {
					updStage = UpdateStage::Failed;
					toastText = "更新失败!";
					toastTimer = 2.0f;
					PlaySound(sndUpdateFail);
				}
			}

			if (toastTimer > 0) toastTimer -= GetFrameTime();

			BeginDrawing();
			ClearBackground(RAYWHITE);
			DrawRectangleGradientH(0, 0, (int)W, (int)H, t.first, t.second);
			DrawTextEx(ft, "主题与安全设置",
			{ W * 0.5f - MeasureTextEx(ft, "主题与安全设置", fontSize * 1.5f, 1).x * 0.5f, H * 0.03f },
			fontSize * 1.5f, 1, c);

			DrawCircleV({W - 35.0f, 35.0f}, 18.0f, GRAY);
			DrawCircleV({W - 35.0f, 35.0f}, 12.0f, WHITE);
			DrawCircleV({W - 35.0f, 35.0f}, 7.5f, BLUE);
			if (inrec(mouse, {W - 60.0f, 10.0f, 50, 50}) && IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
				PlaySound(sndWindowOpen);
				break;
			}

			DrawRectangleRounded(leftArea, 0.05f, 4, { c.r, c.g, c.b, 15 });
			DrawRectangleLinesEx(leftArea, 1, { c.r, c.g, c.b, 50 });
			DrawRectangleRounded(rightArea, 0.05f, 4, { c.r, c.g, c.b, 15 });
			DrawRectangleLinesEx(rightArea, 1, { c.r, c.g, c.b, 50 });

			DrawTextEx(ft, "旧密码:", { rightArea.x + 20, rightArea.y + H * 0.06f }, fontSize * 0.8f, 1, c);
			DrawTextEx(ft, "新密码:", { rightArea.x + 20, rightArea.y + H * 0.16f }, fontSize * 0.8f, 1, c);
			DrawTextEx(ft, "确认密码:", { rightArea.x + 20, rightArea.y + H * 0.26f }, fontSize * 0.8f, 1, c);

			DrawRectangleRounded({rightArea.x + W * 0.10f, rightArea.y + H * 0.05f, W * 0.30f, H * 0.06f}, 0.2f, 4, activeBox == 1 ? Color{c.r, c.g, c.b, 90}: Color{c.r, c.g, c.b, 30});
			DrawRectangleRoundedLines({rightArea.x + W * 0.10f, rightArea.y + H * 0.05f, W * 0.30f, H * 0.06f}, 0.2f, 4, c);
			DrawTextEx(ft, std::string(oldPwd.length(), '*').c_str(), { rightArea.x + W * 0.11f, rightArea.y + H * 0.06f }, fontSize * 0.8f, 1, c);

			DrawRectangleRounded({rightArea.x + W * 0.10f, rightArea.y + H * 0.15f, W * 0.30f, H * 0.06f}, 0.2f, 4, activeBox == 2 ? Color{c.r, c.g, c.b, 90}: Color{c.r, c.g, c.b, 30});
			DrawRectangleRoundedLines({rightArea.x + W * 0.10f, rightArea.y + H * 0.15f, W * 0.30f, H * 0.06f}, 0.2f, 4, c);
			DrawTextEx(ft, std::string(newPwd.length(), '*').c_str(), { rightArea.x + W * 0.11f, rightArea.y + H * 0.16f }, fontSize * 0.8f, 1, c);

			DrawRectangleRounded({rightArea.x + W * 0.10f, rightArea.y + H * 0.25f, W * 0.30f, H * 0.06f}, 0.2f, 4, activeBox == 3 ? Color{c.r, c.g, c.b, 90}: Color{c.r, c.g, c.b, 30});
			DrawRectangleRoundedLines({rightArea.x + W * 0.10f, rightArea.y + H * 0.25f, W * 0.30f, H * 0.06f}, 0.2f, 4, c);
			DrawTextEx(ft, std::string(confirmPwd.length(), '*').c_str(), { rightArea.x + W * 0.11f, rightArea.y + H * 0.26f }, fontSize * 0.8f, 1, c);

			DrawRectangleRounded({rightArea.x + W * 0.10f, rightArea.y + H * 0.30f, W * 0.30f, H * 0.05f}, 0.2f, 4, {c.r, c.g, c.b, 30});
			DrawRectangleRoundedLines({rightArea.x + W * 0.10f, rightArea.y + H * 0.30f, W * 0.30f, H * 0.05f}, 0.2f, 4, c);
			DrawTextEx(ft, "修改密码", { rightArea.x + W * 0.16f, rightArea.y + H * 0.31f }, fontSize * 0.8f, 1, c);

			DrawTextEx(ft, "自动更新:", { rightArea.x + W * 0.16f, rightArea.y + H * 0.39f }, fontSize * 0.8f, 1, c);
			Rectangle switchTrack = { rightArea.x + W * 0.10f, rightArea.y + H * 0.38f, W * 0.06f, W * 0.03f };
			Color trackColor = autoUpdate ? GREEN : Color{ c.r, c.g, c.b, 50 };
			DrawRectangleRounded(switchTrack, 1.0f, 10, trackColor);
			float knobX = autoUpdate ? (switchTrack.x + switchTrack.width - W * 0.015f) : (switchTrack.x + W * 0.015f);
			float knobY = switchTrack.y + switchTrack.height / 2.0f;
			float knobRadius = W * 0.013f;
			DrawCircleV({ knobX, knobY }, knobRadius, WHITE);

			DrawTextEx(ft, "输出精度:", { rightArea.x + 20, rightArea.y + H * 0.49f }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded({rightArea.x + W * 0.10f, rightArea.y + H * 0.48f, W * 0.12f, H * 0.06f}, 0.2f, 4, activeBox == 4 ? Color{c.r, c.g, c.b, 90}: Color{c.r, c.g, c.b, 30});
			DrawRectangleRoundedLines({rightArea.x + W * 0.10f, rightArea.y + H * 0.48f, W * 0.12f, H * 0.06f}, 0.2f, 4, c);
			DrawTextEx(ft, precisionStr.c_str(), { rightArea.x + W * 0.11f, rightArea.y + H * 0.49f }, fontSize * 0.8f, 1, c);

			DrawTextEx(ft, "判断误差:", { rightArea.x + W * 0.23f, rightArea.y + H * 0.49f }, fontSize * 0.8f, 1, c);
			DrawRectangleRounded({rightArea.x + W * 0.24f, rightArea.y + H * 0.48f, W * 0.12f, H * 0.06f}, 0.2f, 4, activeBox == 5 ? Color{c.r, c.g, c.b, 90}: Color{c.r, c.g, c.b, 30});
			DrawRectangleRoundedLines({rightArea.x + W * 0.24f, rightArea.y + H * 0.48f, W * 0.12f, H * 0.06f}, 0.2f, 4, c);
			DrawTextEx(ft, tolStr.c_str(), { rightArea.x + W * 0.25f, rightArea.y + H * 0.49f }, fontSize * 0.8f, 1, c);

			DrawRectangleRounded(checkBtn, 0.2f, 4, updStage == UpdateStage::Downloading ? GRAY : Color{c.r, c.g, c.b, 30});
			DrawRectangleRoundedLines(checkBtn, 0.2f, 4, c);
			DrawTextEx(ft, updStage == UpdateStage::Downloading ? "检查中..." : "检查更新",
			{ checkBtn.x + W * 0.08f, checkBtn.y + H * 0.01f }, fontSize * 0.8f, 1, c);
			if (updStage == UpdateStage::Downloading) {
				DrawRectangle((int)checkBtn.x, (int)(checkBtn.y + checkBtn.height + 10),
				              (int)checkBtn.width, 10, {c.r, c.g, c.b, 30});
				DrawRectangle((int)checkBtn.x, (int)(checkBtn.y + checkBtn.height + 10),
				              (int)(checkBtn.width * updateProg), 10, c);
			}

			if (updStage == UpdateStage::WaitingConfirm) {
				Rectangle btnInstall = { checkBtn.x, checkBtn.y + checkBtn.height + 30, W * 0.14f, H * 0.05f };
				Rectangle btnCancel  = { btnInstall.x + btnInstall.width + 10, btnInstall.y, W * 0.14f, H * 0.05f };
				DrawTextEx(ft, "下载完成，是否安装？", { btnInstall.x, btnInstall.y - 30 }, fontSize * 0.8f, 1, c);
				DrawRectangleRounded(btnInstall, 0.2f, 4, Color{c.r, c.g, c.b, 60});
				DrawRectangleRoundedLines(btnInstall, 0.2f, 4, c);
				DrawTextEx(ft, "安装", { btnInstall.x + W * 0.05f, btnInstall.y + H * 0.01f }, fontSize * 0.8f, 1, c);
				DrawRectangleRounded(btnCancel, 0.2f, 4, Color{c.r, c.g, c.b, 60});
				DrawRectangleRoundedLines(btnCancel, 0.2f, 4, c);
				DrawTextEx(ft, "取消", { btnCancel.x + W * 0.05f, btnCancel.y + H * 0.01f }, fontSize * 0.8f, 1, c);
				if (IsMouseButtonPressed(MOUSE_BUTTON_LEFT)) {
					if (inrec(mouse, btnInstall)) {
						AsyncLaunchCalculator("setup_new.exe");
						updStage = UpdateStage::Done;
						toastText = "已启动安装程序";
						toastTimer = 2.0f;
					} else if (inrec(mouse, btnCancel)) {
						updStage = UpdateStage::Idle;
						toastText = "已取消安装";
						toastTimer = 2.0f;
					}
				}
			}

			DrawRectangleRounded(saveBtn, 0.2f, 4, inrec(mouse, saveBtn) ? Color{c.r, c.g, c.b, 70} : Color{c.r, c.g, c.b, 30});
			DrawRectangleRoundedLines(saveBtn, 0.2f, 4, c);
			DrawTextEx(ft, "保存设置", { saveBtn.x + W * 0.10f, saveBtn.y + H * 0.02f }, fontSize * 0.8f, 1, c);

			if (toastTimer > 0) {
				DrawTextEx(ft, toastText.c_str(),
				{ W * 0.5f - MeasureTextEx(ft, toastText.c_str(), fontSize, 1).x * 0.5f, H * 0.93f },
				fontSize, 1,
				(toastText.find("成功") != std::string::npos || toastText.find("修改") != std::string::npos)
				? GREEN : RED);
			}
			EndDrawing();
		}

		UnloadFont(ft);
		UnloadCodepoints(ccd);
		CloseWindow();
		return 0;
	}

	return 0;
}
