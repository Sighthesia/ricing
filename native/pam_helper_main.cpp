// afloat-native-pam: runs the PAM conversation for the native lock screen.
//
// Kept as a separate, minimal executable so distributions whose PAM stack
// needs extra privileges for unprivileged password checks can grant them to
// this helper alone, never to the shell. It takes no arguments and only
// authenticates the invoking user. Service name and configuration directory
// come from AFLOAT_PAM_SERVICE (default "passwd") and AFLOAT_PAM_CONFIG_DIR
// (default: assets/pam.d next to this executable when present).

#include "pam_helper.h"

#include <cerrno>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <pwd.h>
#include <security/pam_appl.h>
#include <string>
#include <unistd.h>
#include <vector>

namespace {

void secureClear(std::string &value) {
    volatile char *ptr = value.empty() ? nullptr : value.data();
    for (std::size_t i = 0; i < value.size(); ++i)
        ptr[i] = '\0';
    value.clear();
}

struct PamConversationData {
    const char *password = nullptr;
    bool passwordSent = false;
};

struct PamHandle {
    pam_handle_t *h = nullptr;
    int lastRc = PAM_SUCCESS;
    PamHandle() = default;
    PamHandle(const PamHandle &) = delete;
    PamHandle &operator=(const PamHandle &) = delete;
    ~PamHandle() {
        if (h != nullptr)
            pam_end(h, lastRc);
    }
};

void freeReplies(pam_response *replies, int count) {
    for (int j = 0; j < count; ++j)
        if (replies[j].resp != nullptr)
            std::free(replies[j].resp);
    std::free(replies);
}

int pamConversation(int numMsg, const pam_message **msg, pam_response **response, void *appdataPtr) {
    if (numMsg <= 0 || msg == nullptr || response == nullptr || appdataPtr == nullptr)
        return PAM_CONV_ERR;
    auto *data = static_cast<PamConversationData *>(appdataPtr);
    auto *replies = static_cast<pam_response *>(std::calloc(static_cast<std::size_t>(numMsg), sizeof(pam_response)));
    if (replies == nullptr)
        return PAM_BUF_ERR;
    for (int i = 0; i < numMsg; ++i) {
        if (msg[i] == nullptr) {
            freeReplies(replies, i);
            return PAM_CONV_ERR;
        }
        switch (msg[i]->msg_style) {
        case PAM_PROMPT_ECHO_OFF:
            // Hand the password out once: a module that keeps re-prompting
            // after a failure must not get it again.
            if (data->passwordSent) {
                freeReplies(replies, i);
                return PAM_CONV_ERR;
            }
            replies[i].resp = ::strdup(data->password != nullptr ? data->password : "");
            data->passwordSent = true;
            break;
        case PAM_PROMPT_ECHO_ON:
            replies[i].resp = ::strdup("");
            break;
        case PAM_ERROR_MSG:
        case PAM_TEXT_INFO:
            replies[i].resp = nullptr;
            break;
        default:
            freeReplies(replies, i + 1);
            return PAM_CONV_ERR;
        }
        if ((msg[i]->msg_style == PAM_PROMPT_ECHO_OFF || msg[i]->msg_style == PAM_PROMPT_ECHO_ON) &&
            replies[i].resp == nullptr) {
            freeReplies(replies, i + 1);
            return PAM_BUF_ERR;
        }
    }
    *response = replies;
    return PAM_SUCCESS;
}

[[nodiscard]] std::string currentUsername() {
    const uid_t uid = getuid();
    passwd pwd{};
    passwd *result = nullptr;
    std::vector<char> buf(4096);
    while (true) {
        const int rc = getpwuid_r(uid, &pwd, buf.data(), buf.size(), &result);
        if (rc == 0 && result != nullptr)
            return std::string(result->pw_name != nullptr ? result->pw_name : "");
        if (rc != ERANGE)
            return {};
        buf.resize(buf.size() * 2);
        if (buf.size() > (1 << 20))
            return {};
    }
}

[[nodiscard]] std::string resolveConfigDir(const std::string &service) {
    if (const char *dir = std::getenv("AFLOAT_PAM_CONFIG_DIR"); dir != nullptr && *dir == '/')
        return dir;
    std::error_code error;
    const auto exe = std::filesystem::read_symlink("/proc/self/exe", error);
    if (error)
        return {};
    const auto dir = exe.parent_path() / "assets/pam.d";
    if (std::filesystem::is_regular_file(dir / service, error))
        return dir.string();
    return {};
}

struct Outcome {
    pam_helper::Status status = pam_helper::Status::Failed;
    int pamRc = PAM_SUCCESS;
};

[[nodiscard]] Outcome authenticate(const std::string &service, const std::string &confDir,
                                   const std::string &password) {
    const std::string user = currentUsername();
    if (user.empty())
        return Outcome{.status = pam_helper::Status::UserUnavailable, .pamRc = PAM_USER_UNKNOWN};
    PamConversationData convData{.password = password.c_str()};
    const pam_conv conv = {.conv = &pamConversation, .appdata_ptr = &convData};
    PamHandle pamh;
    const int startRc = confDir.empty()
                            ? pam_start(service.c_str(), user.c_str(), &conv, &pamh.h)
                            : pam_start_confdir(service.c_str(), user.c_str(), &conv, confDir.c_str(), &pamh.h);
    if (startRc != PAM_SUCCESS || pamh.h == nullptr)
        return Outcome{.status = pam_helper::Status::StartFailed, .pamRc = startRc};

    int rc = pam_authenticate(pamh.h, 0);
    if (rc == PAM_SUCCESS) {
        // An unprivileged locker may not read the shadow/account database;
        // pam_authenticate already proved identity.
        const int acctRc = pam_acct_mgmt(pamh.h, 0);
        if (acctRc != PAM_SUCCESS && acctRc != PAM_AUTHINFO_UNAVAIL && acctRc != PAM_CRED_INSUFFICIENT)
            rc = acctRc;
    }
    pamh.lastRc = rc;
    if (rc == PAM_SUCCESS) {
        // A credential-provider failure must not reject an otherwise valid unlock.
        pamh.lastRc = pam_setcred(pamh.h, PAM_REFRESH_CRED);
    }
    return Outcome{.status = rc == PAM_SUCCESS ? pam_helper::Status::Success : pam_helper::Status::Failed,
                   .pamRc = rc};
}

} // namespace

int main(int argc, char * /*argv*/[]) {
    if (argc != 1)
        return pam_helper::kExitProtocolError;

    std::uint8_t version = 0;
    if (!pam_helper::readAll(STDIN_FILENO, &version, sizeof(version)))
        return pam_helper::kExitProtocolError;
    if (version != pam_helper::kProtocolVersion) {
        (void)pam_helper::writeAll(STDOUT_FILENO, &pam_helper::kProtocolVersion, sizeof(pam_helper::kProtocolVersion));
        return pam_helper::kExitProtocolError;
    }
    std::uint32_t len = 0;
    if (!pam_helper::readAll(STDIN_FILENO, &len, sizeof(len)) || len > pam_helper::kMaxPasswordBytes)
        return pam_helper::kExitProtocolError;
    std::string password(len, '\0');
    if (len > 0 && !pam_helper::readAll(STDIN_FILENO, password.data(), len)) {
        secureClear(password);
        return pam_helper::kExitProtocolError;
    }

    const char *envService = std::getenv("AFLOAT_PAM_SERVICE");
    const std::string service = envService != nullptr && *envService ? envService : "passwd";
    const std::string confDir = resolveConfigDir(service);
    const Outcome outcome = authenticate(service, confDir, password);
    secureClear(password);

    const auto status = static_cast<std::uint8_t>(outcome.status);
    const auto pamRc = static_cast<std::int32_t>(outcome.pamRc);
    if (!pam_helper::writeAll(STDOUT_FILENO, &pam_helper::kProtocolVersion, sizeof(pam_helper::kProtocolVersion)) ||
        !pam_helper::writeAll(STDOUT_FILENO, &status, sizeof(status)) ||
        !pam_helper::writeAll(STDOUT_FILENO, &pamRc, sizeof(pamRc)))
        return pam_helper::kExitProtocolError;
    return outcome.status == pam_helper::Status::Success ? pam_helper::kExitSuccess : pam_helper::kExitFailure;
}
