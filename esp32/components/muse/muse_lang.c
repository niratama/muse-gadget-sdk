/*
 * Copyright (c) Meta Platforms, Inc. and affiliates.
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *     http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "muse_lang.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "muse_text.h"
#include "sdkconfig.h"
#if !CONFIG_MUSE_UI_FREEINK
#include "lvgl.h"
#endif

/*
 * A translation is looked up by its English text, so a caption the code
 * changes falls back to English rather than to the wrong words.
 * test_muse_lang.py checks that each English text is still in the code, that
 * a translation keeps its format conversions and status names the English's
 * case, and that every letter is one its fonts have. A language adds its
 * tables, the Montserrat sizes its letters need and a Kconfig choice. The
 * touch boards' settings pages (muse_settings_ui.c) are translated in
 * Brazilian Portuguese only; their text goes through muse_lang_menu.
 */
typedef struct {
    const char *en, *text;
} muse_lang_entry_t;

#if CONFIG_MUSE_UI_LANG_VI || CONFIG_MUSE_UI_LANG_PT_BR || CONFIG_MUSE_UI_LANG_JA
#if CONFIG_MUSE_UI_LANG_VI
/* Short names, in sentence case like the English: they head the
 * screen. A turn's listening, thinking and speaking show no name.
 * READY: muse_ui.c sizes the state row with it. */
static const muse_lang_entry_t STATUS[] = {
    { "Waking up", "Đang khởi động" },
    { "READY", "SẴN SÀNG" },
    { "Ready", "Sẵn sàng" },
    { "Error", "Lỗi" },
    { "Goodbye", "Tạm biệt" },
    { "Wi-Fi off", "Wi-Fi đang tắt" },
    { "Set up Wi-Fi", "Chưa cài Wi-Fi" },
    { "No Wi-Fi", "Không có Wi-Fi" },
    { "Reconnecting", "Đang kết nối lại" },
    { "Connecting", "Đang kết nối" },
    { "Can't reach Muse", "Không kết nối được" },
    { "USB power", "Nguồn USB" },
    { "Charging %d%%", "Đang sạc %d%%" },
    { "Battery %d%%", "Pin %d%%" },
};

/* Sentence case: a capital with two marks (Ấ, Ễ) is cramped in 16 px. */
static const muse_lang_entry_t MESSAGES[] = {
    /* The voice path (muse_voice.c, muse_app.c) */
    { "Waking up...", "Đang khởi động..." },
    { "Recording...", "Đang ghi âm..." },
    { "Recording %.1fs", "Đang ghi âm %.1fs" },
    { "Sending voice note", "Đang gửi tin nhắn thoại" },
    { "Note sent, waiting for Muse", "Đã gửi, đang chờ Muse" },
    { "Hold to talk", "Giữ nút lâu hơn để nói" },   /* a press too short to count */
    { "Record a longer note", "Hãy ghi âm lâu hơn" },
    { "Microphone error, try again", "Lỗi mic - thử lại" },
    { "Set up Muse first", "Hãy cài đặt Muse trước" },
    { "Not now", "Để sau" },   /* a re-setup's prompt dismissed */
    { "No Wi-Fi", "Không có Wi-Fi" },
    { "Can't reach Muse", "Không kết nối được Muse" },
    { "Didn't catch that", "Chưa nghe rõ, nói lại nhé" },
    { "Missed that. Say it again.", "Chưa nghe rõ, nói lại nhé" },
    { "Audio didn't start", "Lỗi khởi động âm thanh" },
    /* Notes saved to send later */
    { "Couldn't save the note", "Không lưu được tin nhắn" },
    { "Saved, will try again", "Đã lưu, sẽ thử lại" },
    { "Saved, sends when online", "Đã lưu, sẽ gửi khi có mạng" },
    { "Sending saved note", "Đang gửi tin nhắn đã lưu" },
    { "Saved note sent", "Đã gửi tin nhắn đã lưu" },
    { "COULDN'T SEND A SAVED NOTE", "Không gửi được tin nhắn đã lưu" },
    { "Saved note: will try again", "Tin nhắn đã lưu: sẽ thử lại" },
    { "Notes still waiting to send", "Còn tin nhắn chờ gửi" },
    { "MAY HAVE SENT - SEE MUSE APP", "Có thể đã gửi: xem app Muse" },
    /* A turn that failed (Muse's own errors, muse_chat*.c) */
    { "CAN'T REACH MUSE", "Không kết nối được Muse" },
    { "MUSE NOT SET UP", "Chưa cài đặt Muse" },
    { "LOST CONNECTION TO MUSE", "Mất kết nối với Muse" },
    { "NO REPLY FROM MUSE", "Muse chưa trả lời" },
    { "DIDN'T CATCH THAT", "Chưa nghe rõ, nói lại nhé" },
    { "MUSE STOPPED LISTENING", "Muse đã ngừng nghe" },
    { "MUSE COULDN'T LISTEN", "Muse không nghe được" },
    { "MUSE DIDN'T TAKE IT", "Muse không nhận tin nhắn" },
    { "INTERRUPTED", "Đã bị ngắt" },
    { "CANCELLED", "Đã huỷ" },
    { "SETTINGS CHANGED", "Đã đổi cài đặt" },
    { "REPLY TOO LONG", "Câu trả lời quá dài" },
    { "REPLY TOO LONG: SEE MUSE APP", "Trả lời quá dài: xem app Muse" },
    { "REPLY BUFFER LIMIT - TRY AGAIN", "Bộ nhớ đệm đầy, thử lại nhé" },
    { "MUSE REPLY ACCESS DENIED (403)", "Muse từ chối truy cập (403)" },
    { "MUSE REPLY AUTH REQUIRED (401)", "Muse cần đăng nhập lại (401)" },
    { "CAN'T SUBSCRIBE TO MUSE", "Không nhận được tin từ Muse" },
    { "CAN'T KEEP UP", "Xử lý không kịp" },
    { "OUT OF MEMORY", "Hết bộ nhớ" },
    /* Buttons and power */
    { "Speaker on", "Đã bật loa" },
    { "Speaker off", "Đã tắt loa" },
    { "Hold to mute", "Giữ để tắt tiếng" },
    { "Hold to unmute", "Giữ để bật tiếng" },
    { "Hold to power off", "Giữ để tắt máy" },
    { "Goodbye!", "Tạm biệt!" },
    { "Couldn't power off", "Không tắt được máy" },
    { "Phone setup on", "Đã bật cài đặt qua điện thoại" },
    { "Phone setup: %s", "Cài qua ĐT: %s" },
    { "Phone setup off", "Đã tắt cài đặt qua điện thoại" },
    { "Resetting...", "Đang đặt lại..." },
    { "RESTARTING...", "Đang khởi động lại..." },
};

/* The button menu (muse_menu.c) and the pairing card (muse_ui.c): sentence
 * case, in Montserrat, but for the titles and pages, drawn in unscii, whose
 * accented letters come from the caption font. */
static const muse_lang_entry_t MENU[] = {
    /* Rows */
    { "Volume", "Âm lượng" },
    { "Speaker", "Loa" },
    { "Brightness", "Độ sáng" },
    { "Mic gain", "Độ nhạy mic" },
    { "Auto-sleep", "Tự ngủ" },
    { "Text size", "Cỡ chữ" },
    { "Phone setup", "Cài qua điện thoại" },
    { "Status", "Trạng thái" },
    { "Battery", "Pin" },
    { "Reset pairing", "Đặt lại ghép nối" },
    { "Screen off", "Tắt màn hình" },
    { "Power off", "Tắt máy" },
    { "Close menu", "Đóng menu" },
    /* What the talk button does */
    { "Change", "Đổi" },
    { "Toggle", "Bật/tắt" },
    { "Open", "Mở" },
    { "Select", "Chọn" },
    { "Close", "Đóng" },
    { "Back", "Quay lại" },
    { "Reset", "Đặt lại" },
    { "Cancel", "Huỷ" },
    { "Esc Back", "Esc Quay lại" },
    { "Esc Cancel", "Esc Huỷ" },
    { LV_SYMBOL_DOWN " Down", LV_SYMBOL_DOWN " Xuống" },
    { "Down " LV_SYMBOL_RIGHT, "Xuống " LV_SYMBOL_RIGHT },
    /* Values */
    { "On", "Bật" },
    { "Off", "Tắt" },
    { "Not set", "Chưa cài" },
    { "Joining", "Đang vào" },
    { "Failed", "Lỗi" },
    { "Not found", "Không thấy" },
    { "Never", "Không bao giờ" },
    { "30 s", "30 giây" },
    { "1 min", "1 phút" },
    { "2 min", "2 phút" },
    { "5 min", "5 phút" },
    { "10 min", "10 phút" },
    { "Small", "Nhỏ" },
    { "Medium", "Vừa" },
    { "Large", "Lớn" },
    { "Extra small", "Rất nhỏ" },
    { "Extra large", "Rất lớn" },
    { "Custom", "Tuỳ chỉnh" },
    /* Titles: the menu's, upper case; the others are their rows' names above */
    { "MENU", "CÀI ĐẶT" },
    { "MENU  ^v Move  <> Change", "CÀI ĐẶT  ^v Chọn  <> Đổi" },
    /* Pages, their columns lined up as in the English */
    { "Wi-Fi %s\nIP    %s\nLink  %s\nMuse  %s\nPhone %s\nPower %s\nVer   %s",
      "Wi-Fi %s\nIP    %s\nLink  %s\nMuse  %s\nĐT    %s\nNguồn %s\nBản   %s" },
    { "off", "tắt" },
    { "offline", "mất mạng" },
    { "Connected", "Đã kết nối" },
    { "Starting", "Đang khởi động" },
    { "Ready to pair", "Chờ ghép nối" },
    { "App connected", "App đã kết nối" },
    { "Confirm pairing", "Xác nhận ghép nối" },
    { "Connecting", "Đang kết nối" },
    { "Online", "Trực tuyến" },
    { "Offline", "Ngoại tuyến" },
    { "Error", "Lỗi" },
    { "Not set up", "Chưa cài" },
    { "Saved", "Đã lưu" },
    { "Can't connect", "Không kết nối được" },
    { "Unplug USB to\nmeasure how\nlong the\nbattery lasts.", "Rút USB để\nđo xem pin\ndùng được\nbao lâu." },
    { "%s %s\nBatt  %d>%d%%\nRate  %s\nFull  %s\nOff   %s\nSleep %s\nWakes %s\nBusy  %s",
      "%s %s\nPin   %d>%d%%\nHao   %s\nĐầy   %s\nTắt   %s\nNgủ   %s\nThức  %s\nBận   %s" },
    { "On batt", "Dùng pin" },
    { "Last run", "Lần trước" },
    { "Turn Muse off?\n\nPress the %s button to turn it back on.", "Tắt Muse?\n\nBấm nút %s để bật lại." },
    { "Forget Wi-Fi and the Muse app pairing, then restart?", "Quên Wi-Fi và ghép nối app Muse, rồi khởi động lại?" },
    /* The pairing card */
    { "Pairing code", "Mã ghép nối" },
    { "Enter on phone", "Nhập trên điện thoại" },
    { "Enter it on your phone", "Nhập mã trên điện thoại" },
    { "Press", "Bấm" },
    { "Press button", "Bấm nút" },
    { "%s button", "Nút %s" },
    { "Press the %s button", "Bấm nút %s" },
    { "Muse app", "App Muse" },
    { "Pair with Muse", "Ghép nối với Muse" },
    { "Confirm", "Xác nhận" },
    { "Tap Confirm to pair", "Chạm Xác nhận để ghép nối" },
};

#elif CONFIG_MUSE_UI_LANG_PT_BR
/* Short names, in sentence case like the English (READY: muse_ui.c sizes
 * the state row with it): they head the screen. No accents, so the unscii
 * status font draws them as it is. */
static const muse_lang_entry_t STATUS[] = {
    { "Waking up", "Iniciando" },
    { "READY", "PRONTO" },
    { "Ready", "Pronto" },
    { "Error", "Erro" },
    { "Goodbye", "Tchau" },
    { "Wi-Fi off", "Wi-Fi desligado" },
    { "Set up Wi-Fi", "Configure o Wi-Fi" },
    { "No Wi-Fi", "Sem Wi-Fi" },
    { "Reconnecting", "Reconectando" },
    { "Connecting", "Conectando" },
    { "Can't reach Muse", "Sem conexao" },
    { "USB power", "Energia USB" },
    { "Charging %d%%", "Carregando %d%%" },
    { "Battery %d%%", "Bateria %d%%" },
};

/* Upper case like the English; accented capitals come from the caption
 * font (CONFIG_MUSE_LATIN_FONT). */
static const muse_lang_entry_t MESSAGES[] = {
    /* The voice path */
    { "Waking up...", "INICIANDO..." },
    { "LISTENING...", "OUVINDO..." },
    { "Recording...", "GRAVANDO..." },
    { "LISTENING %.1fs", "OUVINDO %.1fs" },
    { "Recording %.1fs", "GRAVANDO %.1fs" },
    { "Sending voice note", "ENVIANDO ÁUDIO" },
    { "Note sent, waiting for Muse", "ENVIADO - AGUARDANDO O MUSE" },
    { "Hold to talk", "SEGURE MAIS PARA FALAR" },
    { "Record a longer note", "GRAVE UM ÁUDIO MAIS LONGO" },
    { "Microphone error, try again", "ERRO NO MICROFONE - TENTE DE NOVO" },
    { "SET UP MUSE FIRST", "CONFIGURE O MUSE PRIMEIRO" },
    { "Set up Muse first", "CONFIGURE O MUSE PRIMEIRO" },
    { "Not now", "AGORA NÃO" },
    { "No Wi-Fi", "SEM WI-FI" },
    { "Audio didn't start", "FALHA AO INICIAR O ÁUDIO" },
    { "Muse has an answer", "O MUSE TEM UMA RESPOSTA" },
    { "No reply yet", "AINDA SEM RESPOSTA" },
    { "One moment...", "UM MOMENTO..." },
    { "Input lost, press again", "ENTRADA PERDIDA - APERTE DE NOVO" },
    { "Mic buffer full, release and retry", "MIC CHEIO - SOLTE E TENTE DE NOVO" },
    { "Reply missed, hold to try again", "RESPOSTA PERDIDA - SEGURE E REPITA" },
    /* Notes saved to send later */
    { "Couldn't save the note", "NÃO DEU PARA SALVAR O ÁUDIO" },
    { "Saved, will try again", "SALVO, VOU TENTAR DE NOVO" },
    { "Saved, sends when online", "SALVO, ENVIA QUANDO TIVER REDE" },
    { "Sending saved note", "ENVIANDO ÁUDIO SALVO" },
    { "Saved note sent", "ÁUDIO SALVO ENVIADO" },
    { "COULDN'T SEND A SAVED NOTE", "NÃO DEU PARA ENVIAR O ÁUDIO SALVO" },
    { "Saved note: will try again", "ÁUDIO SALVO: VOU TENTAR DE NOVO" },
    { "Notes still waiting to send", "ÁUDIOS AINDA AGUARDANDO ENVIO" },
    { "MAY HAVE SENT - SEE MUSE APP", "PODE TER SIDO ENVIADO: VEJA NO APP" },
    /* A turn that failed */
    { "CAN'T REACH MUSE", "SEM CONEXÃO COM O MUSE" },
    { "Can't reach Muse", "SEM CONEXÃO COM O MUSE" },
    { "MUSE NOT SET UP", "MUSE NÃO CONFIGURADO" },
    { "LOST CONNECTION TO MUSE", "CONEXÃO COM O MUSE PERDIDA" },
    { "NO REPLY FROM MUSE", "O MUSE NÃO RESPONDEU" },
    { "DIDN'T CATCH THAT", "NÃO ENTENDI, FALE DE NOVO" },
    { "Didn't catch that", "NÃO ENTENDI, FALE DE NOVO" },
    { "Missed that. Say it again.", "NÃO ENTENDI, FALE DE NOVO" },
    { "MUSE STOPPED LISTENING", "O MUSE PAROU DE OUVIR" },
    { "MUSE COULDN'T LISTEN", "O MUSE NÃO CONSEGUIU OUVIR" },
    { "MUSE DIDN'T TAKE IT", "O MUSE NÃO RECEBEU" },
    { "INTERRUPTED", "INTERROMPIDO" },
    { "CANCELLED", "CANCELADO" },
    { "SETTINGS CHANGED", "CONFIGURAÇÕES ALTERADAS" },
    { "REPLY TOO LONG", "RESPOSTA LONGA DEMAIS" },
    { "REPLY TOO LONG: SEE MUSE APP", "RESPOSTA LONGA: VEJA NO APP" },
    { "REPLY BUFFER LIMIT - TRY AGAIN", "LIMITE DE RESPOSTA - TENTE DE NOVO" },
    { "MUSE REPLY ACCESS DENIED (403)", "ACESSO NEGADO PELO MUSE (403)" },
    { "MUSE REPLY AUTH REQUIRED (401)", "O MUSE PEDIU LOGIN (401)" },
    { "CAN'T SUBSCRIBE TO MUSE", "SEM RECEBER MENSAGENS DO MUSE" },
    { "CAN'T KEEP UP", "NÃO ESTOU DANDO CONTA" },
    { "OUT OF MEMORY", "SEM MEMÓRIA" },
    /* Live calls */
    { "Connecting to Muse...", "CONECTANDO AO MUSE..." },
    { "Hanging up...", "DESLIGANDO..." },
    { "Hold yellow to talk", "SEGURE O AMARELO PARA FALAR" },
    { "In a call, press to hang up", "EM CHAMADA - APERTE P/ DESLIGAR" },
    /* Buttons and power */
    { "Speaker on", "ALTO-FALANTE LIGADO" },
    { "Speaker off", "ALTO-FALANTE DESLIGADO" },
    { "Hold to mute", "SEGURE PARA SILENCIAR" },
    { "Hold to unmute", "SEGURE PARA ATIVAR O SOM" },
    { "Hold to power off", "SEGURE PARA DESLIGAR" },
    { "Goodbye!", "TCHAU!" },
    { "Couldn't power off", "NÃO DEU PARA DESLIGAR" },
    { "Phone setup on", "CONFIG. PELO CELULAR LIGADA" },
    { "Phone setup: %s", "CONFIG. CELULAR: %s" },
    { "Phone setup off", "CONFIG. PELO CELULAR DESLIGADA" },
    { "Resetting...", "REDEFININDO..." },
    { "RESTARTING...", "REINICIANDO..." },
};

/* The button menu (muse_menu.c), the pairing card (muse_ui.c), the latest
 * reply page and the touch settings pages: sentence case, in Montserrat
 * with its Portuguese letters (fonts/muse_font_pt_<px>.c). */
static const muse_lang_entry_t MENU[] = {
    /* Rows */
    { "Volume", "Volume" },
    { "Speaker", "Alto-falante" },
    { "Brightness", "Brilho" },
    { "Mic gain", "Ganho do mic" },
    { "Auto-sleep", "Repouso automático" },
    { "Text size", "Tamanho do texto" },
    { "Phone setup", "Config. pelo celular" },
    { "Status", "Status" },
    { "Battery", "Bateria" },
    { "Reset pairing", "Refazer pareamento" },
    { "Screen off", "Apagar a tela" },
    { "Power off", "Desligar" },
    { "Close menu", "Fechar menu" },
    /* What the talk button does */
    { "Change", "Mudar" },
    { "Toggle", "Alternar" },
    { "Open", "Abrir" },
    { "Select", "Escolher" },
    { "Close", "Fechar" },
    { "Back", "Voltar" },
    { "Reset", "Redefinir" },
    { "Cancel", "Cancelar" },
    { "Esc Back", "Esc Voltar" },
    { "Esc Cancel", "Esc Cancelar" },
    { LV_SYMBOL_DOWN " Down", LV_SYMBOL_DOWN " Descer" },
    { "Down " LV_SYMBOL_RIGHT, "Descer " LV_SYMBOL_RIGHT },
    /* Values */
    { "On", "Ligado" },
    { "Off", "Desligado" },
    { "Not set", "Não definido" },
    { "Joining", "Entrando" },
    { "Failed", "Falhou" },
    { "Not found", "Não encontrada" },
    { "Never", "Nunca" },
    { "30 s", "30 s" },
    { "1 min", "1 min" },
    { "2 min", "2 min" },
    { "5 min", "5 min" },
    { "10 min", "10 min" },
    { "Small", "Pequeno" },
    { "Medium", "Médio" },
    { "Large", "Grande" },
    { "Extra small", "Muito pequeno" },
    { "Extra large", "Muito grande" },
    { "Custom", "Personalizado" },
    /* Titles: the menu's, upper case; the others are their rows' names above */
    { "MENU", "MENU" },
    { "MENU  ^v Move  <> Change", "MENU  ^v Mover  <> Mudar" },
    /* Pages, their columns lined up as in the English */
    { "Wi-Fi %s\nIP    %s\nLink  %s\nMuse  %s\nPhone %s\nPower %s\nVer   %s", "Wi-Fi %s\nIP    %s\nLink  %s\nMuse  %s\nCel   %s\nEnerg %s\nVer   %s" },
    { "off", "desl." },
    { "offline", "offline" },
    { "Connected", "Conectado" },
    { "Starting", "Iniciando" },
    { "Ready to pair", "Pronto para parear" },
    { "App connected", "App conectado" },
    { "Confirm pairing", "Confirme o pareamento" },
    { "Connecting", "Conectando" },
    { "Online", "Online" },
    { "Offline", "Offline" },
    { "Error", "Erro" },
    { "Not set up", "Não configurado" },
    { "Saved", "Salvo" },
    { "Can't connect", "Sem conexão" },
    { "Unplug USB to\nmeasure how\nlong the\nbattery lasts.", "Tire o USB\npara medir\nquanto a\nbateria dura." },
    { "%s %s\nBatt  %d>%d%%\nRate  %s\nFull  %s\nOff   %s\nSleep %s\nWakes %s\nBusy  %s", "%s %s\nBat   %d>%d%%\nTaxa  %s\nCheia %s\nApag  %s\nSono  %s\nAcord %s\nOcup  %s" },
    { "On batt", "Na bateria" },
    { "Last run", "Última" },
    { "Turn Muse off?\n\nPress the %s button to turn it back on.", "Desligar o Muse?\n\nAperte o botão %s para religar." },
    { "Forget Wi-Fi and the Muse app pairing, then restart?", "Esquecer o Wi-Fi e o pareamento do app Muse e reiniciar?" },
    /* The pairing card */
    { "Pairing code", "Código de pareamento" },
    { "Enter on phone", "Digite no celular" },
    { "Enter it on your phone", "Digite no seu celular" },
    { "Press", "Aperte" },
    { "Press button", "Aperte o botão" },
    { "%s button", "Botão %s" },
    { "Press the %s button", "Aperte o botão %s" },
    { "Muse app", "App Muse" },
    { "Pair with Muse", "Parear com o app Muse" },
    { "Confirm", "Confirmar" },
    { "Tap Confirm to pair", "Toque em Confirmar" },
    /* The latest reply page (muse_latest_reply.c) */
    { "LATEST REPLY", "ÚLTIMA RESPOSTA" },
    { "No reply yet", "Ainda sem resposta" },
    { "New reply", "Nova resposta" },
    { "Latest reply unavailable", "Última resposta indisponível" },
    /* The touch settings pages (muse_settings_ui.c) */
    { "Settings", "CONFIGURAÇÕES" },
    { "Run apps", "Rodar apps" },
    { "Apps", "Apps" },
    { "Muse", "Muse" },
    { "Bluetooth", "Bluetooth" },
    { "Screen", "Tela" },
    { "Sound", "Som" },
    { "Sleep", "Repouso" },
    { "Phone camera", "Câmera do celular" },
    { "Not nearby", "Fora de alcance" },
    { "Mic only", "Só microfone" },
    { "No audio", "Sem áudio" },
    { "Muted", "Mudo" },
    { "Ready", "Pronto" },
    { "No phone", "Sem celular" },
    { "30 seconds", "30 segundos" },
    { "1 minute", "1 minuto" },
    { "2 minutes", "2 minutos" },
    { "5 minutes", "5 minutos" },
    { "Show", "Mostrar" },
    { "Hide", "Ocultar" },
    { "Password", "Senha" },
    { "Empty if it's open", "Vazio se for aberta" },
    { "Other network", "Outra rede" },
    { "Network name", "Nome da rede" },
    { "Saved networks", "Redes salvas" },
    { "Tap to forget", "Toque para esquecer" },
    { "Hidden", "Oculta" },
    { "saved", "salva" },
    { "secured", "protegida" },
    { "open", "aberta" },
    { "saved  ", "salva  " },
    { "open  ", "aberta  " },
    { "No networks found", "Nenhuma rede encontrada" },
    { "WI-FI", "WI-FI" },
    { LV_SYMBOL_REFRESH "  Scan for networks", LV_SYMBOL_REFRESH "  Procurar redes" },
    { "Other network...", "Outra rede..." },
    { "MAC address", "Endereço MAC" },
    { "Muse remembers up to 8 networks and joins the strongest one in range. Tap a saved one twice to forget it.", "O Muse lembra até 8 redes e entra na de sinal mais forte. Toque duas vezes numa rede salva para esquecê-la." },
    { "Wi-Fi is off", "Wi-Fi desligado" },
    { "No saved networks. Scan and pick one.", "Nenhuma rede salva. Procure e escolha uma." },
    { "Joining %s\n%s", "Entrando em %s\n%s" },
    { "Connected to %s\n%s", "Conectado a %s\n%s" },
    { "Connected to %s\n%s  -  %d dBm", "Conectado a %s\n%s  -  %d dBm" },
    { "No saved network nearby\nLooking again within a minute", "Nenhuma rede salva por perto\nProcurando de novo em até 1 minuto" },
    { "Couldn't join %s\n%s", "Não deu para entrar em %s\n%s" },
    { "Scanning...", "Procurando..." },
    { "PROXY", "PROXY" },
    { "Configure Proxy", "Configurar proxy" },
    { "Port", "Porta" },
    { "Username", "Usuário" },
    { "Save", "Salvar" },
    { "Proxy server", "Servidor proxy" },
    { "Host name or IP", "Nome do host ou IP" },
    { "Proxy port", "Porta do proxy" },
    { "Proxy username", "Usuário do proxy" },
    { "Proxy password", "Senha do proxy" },
    { "Invalid; select mode", "Inválido; escolha o modo" },
    { "Check server, port and authentication", "Confira servidor, porta e autenticação" },
    { "Saving...", "Salvando..." },
    { "Save failed; try again", "Não deu para salvar; tente de novo" },
    { "Busy or network forgotten; try again", "Ocupado ou rede esquecida; tente de novo" },
    { "Cloud connections use this network's proxy. Local traffic stays direct.", "As conexões com a nuvem usam o proxy desta rede. O tráfego local continua direto." },
    { "SDK token", "Token do SDK" },
    { "Empty keeps the current one; a new one restarts", "Vazio mantém o atual; um novo reinicia" },
    { "Muse server", "Servidor do Muse" },
    { "Empty for the default", "Vazio para o padrão" },
    { "VM ID", "ID da VM" },
    { "Optional", "Opcional" },
    { "Device token", "Token do aparelho" },
    { "Empty keeps the current one", "Vazio mantém o atual" },
    { "Resetting...", "Redefinindo..." },
    { "Tap again to reset", "Toque de novo para redefinir" },
    { "MUSE", "MUSE" },
    { "Server", "Servidor" },
    { "Test connection", "Testar conexão" },
    { "not paired", "não pareado" },
    { "paired", "pareado" },
    { "paired with another SDK token, pair again to use this one", "pareado com outro token do SDK; pareie de novo para usar este" },
    { "Muse app: %s\n%s", "App Muse: %s\n%s" },
    { "Set here", "Definido aqui" },
    { "Set", "Definido" },
    { "Not a token", "Não é um token" },
    { "Not allowed", "Não permitido" },
    { "Not saved", "Não salvo" },
    { "Forget paired phones", "Esquecer celulares pareados" },
    { "Visible as %s", "Visível como %s" },
    { "Phone connected\n%s", "Celular conectado\n%s" },
    { "Paired", "Pareado" },
    { "Waiting for pairing", "Aguardando pareamento" },
    { "Voice notes", "Mensagens de voz" },
    { "Off: hold yellow to talk live, release to listen; blue ends the call. On: hold yellow to send a voice note. Applies to the next call.", "Desligado: segure o amarelo para falar ao vivo, solte para ouvir; o azul encerra a chamada. Ligado: segure o amarelo para mandar uma mensagem de voz. Vale a partir da próxima chamada." },
    { "Mic level", "Nível do mic" },
    { "Talk at arm's length: the bar should reach green (-30 to -15 dBFS) without going orange.", "Fale a um braço de distância: a barra deve chegar ao verde (-30 a -15 dBFS) sem passar para o laranja." },
    { LV_SYMBOL_EYE_CLOSE "  Sleep now", LV_SYMBOL_EYE_CLOSE "  Apagar agora" },
    { "Screen timeout on battery", "Tempo limite da tela na bateria" },
    { "On USB the screen stays on, charging or charged. Tap the screen, press a button or plug in USB to wake.", "No USB a tela fica acesa, carregando ou já carregada. Toque na tela, aperte um botão ou conecte o USB para acordar." },
    { "Used", "Usado" },
    { "A full charge", "Carga completa" },
    { "Chip asleep", "Chip dormindo" },
    { "Wakes", "Despertares" },
    { "CPU busy", "CPU ocupada" },
    { LV_SYMBOL_REFRESH "  Start over", LV_SYMBOL_REFRESH "  Recomeçar" },
    { "Measures from unplugging USB until it's plugged back in. The gauge moves in 1% steps, so give it a few hours. Chip asleep is time in light sleep; CPU busy is time a core was running a task.", "Mede do momento em que o USB sai até ele voltar. O medidor anda de 1% sem frações, então espere algumas horas. Chip dormindo é o tempo em sono leve; CPU ocupada é o tempo em que um núcleo executou uma tarefa." },
    { "%d h %d min", "%d h %d min" },
    { "%d min", "%d min" },
    { "No battery", "Sem bateria" },
    { "Unplug USB to start measuring.", "Tire o USB para começar a medir." },
    { "On battery for %s", "Na bateria há %s" },
    { "Last run: %s on battery", "Última vez: %s na bateria" },
    { "None", "Nada" },
    { "lasts ~%d h", "dura ~%d h" },
    { "measuring", "medindo" },
    { "%d%% so far", "%d%% até agora" },
    { "Also kept awake by: %s", "Também acordado por: %s" },
    { LV_SYMBOL_POWER "  Power off", LV_SYMBOL_POWER "  Desligar" },
    { "Restart", "Reiniciar" },
};
#elif CONFIG_MUSE_UI_LANG_JA
static const muse_lang_entry_t STATUS[] = {
    { "Waking up", "起動中" },
    { "READY", "待機中" },
    { "Ready", "待機中" },
    { "Working", "処理中" },
    { "Error", "エラー" },
    { "Goodbye", "おやすみ" },
    { "Wi-Fi off", "Wi-Fi オフ" },
    { "Set up Wi-Fi", "Wi-Fi 未設定" },
    { "No Wi-Fi", "Wi-Fi なし" },
    { "Reconnecting", "再接続中" },
    { "Connecting", "接続中" },
    { "Can't reach Muse", "Muse 未接続" },
    { "USB power", "USB 給電" },
    { "Charging %d%%", "充電中 %d%%" },
    { "Battery %d%%", "電池 %d%%" },
};

static const muse_lang_entry_t MESSAGES[] = {
    /* Voice path & wake word */
    { "Waking up...", "起動しています..." },
#if CONFIG_MUSE_WAKEWORD_MODEL_NEE_GOMA
    { "HEY MUSE HEARD - SPEAK NOW", "「ねぇ、ごま」を検出・どうぞ" },
#else
    { "HEY MUSE HEARD - SPEAK NOW", "Hey Muse を検出・どうぞ" },
#endif
    { "LISTENING...", "聞いています..." },
    { "Recording...", "録音中..." },
    { "LISTENING %.1fs", "録音中 %.1fs" },
    { "Recording %.1fs", "録音中 %.1fs" },
    { "Sending voice note", "音声を送信中..." },
    { "Note sent, waiting for Muse", "送信済み・返答待ち" },
    { "Hold to talk", "長押しして話してください" },
    { "Hold the screen to talk", "画面を長押しして話してください" },
    { "Record a longer note", "もう少し長く話してください" },
    { "Microphone error, try again", "マイクエラー・再試行してください" },
    { "SET UP MUSE FIRST", "先に Muse を設定してください" },
    { "Set up Muse first", "先に Muse を設定してください" },
    { "Not now", "あとで" },
    { "No Wi-Fi", "Wi-Fi に接続されていません" },
    { "Audio didn't start", "オーディオを開始できません" },
    { "Muse has an answer", "Muse から返答があります" },
    { "No reply yet", "まだ返答がありません" },
    { "One moment...", "少々お待ちください..." },
    { "Input lost, press again", "入力が途切れました・もう一度" },
    { "Mic buffer full, release and retry", "マイク満杯・離して再試行" },
    { "Reply missed, hold to try again", "返答を受信できませんでした" },
    /* Offline saved notes */
    { "Couldn't save the note", "音声を保存できませんでした" },
    { "Saved, will try again", "保存済み・あとで再送します" },
    { "Saved, sends when online", "保存済み・接続時に送信します" },
    { "Sending saved note", "保存した音声を送信中" },
    { "Saved note sent", "保存した音声を送信しました" },
    { "COULDN'T SEND A SAVED NOTE", "保存した音声を送信できません" },
    { "Saved note: will try again", "保存音声：あとで再送します" },
    { "Notes still waiting to send", "未送信の音声が残っています" },
    { "MAY HAVE SENT - SEE MUSE APP", "送信済みの可能性・アプリを確認" },
    /* Errors */
    { "CAN'T REACH MUSE", "Muse に接続できません" },
    { "Can't reach Muse", "Muse に接続できません" },
    { "MUSE NOT SET UP", "Muse が未設定です" },
    { "LOST CONNECTION TO MUSE", "Muse との接続が切れました" },
    { "NO REPLY FROM MUSE", "Muse から応答がありません" },
    { "DIDN'T CATCH THAT", "聞き取れませんでした" },
    { "Didn't catch that", "聞き取れませんでした" },
    { "Missed that. Say it again.", "聞き取れませんでした・もう一度" },
    { "MUSE STOPPED LISTENING", "Muse の聞き取りが停止しました" },
    { "MUSE COULDN'T LISTEN", "Muse が聞き取れませんでした" },
    { "MUSE DIDN'T TAKE IT", "Muse が受信できませんでした" },
    { "INTERRUPTED", "中断しました" },
    { "CANCELLED", "キャンセルしました" },
    { "SETTINGS CHANGED", "設定を変更しました" },
    { "REPLY TOO LONG", "返答が長すぎます" },
    { "REPLY TOO LONG: SEE MUSE APP", "返答が長すぎます・アプリで確認" },
    { "REPLY BUFFER LIMIT - TRY AGAIN", "受信上限・もう一度お試しください" },
    { "MUSE REPLY ACCESS DENIED (403)", "アクセス拒否 (403)" },
    { "MUSE REPLY AUTH REQUIRED (401)", "認証エラー (401)" },
    { "CAN'T SUBSCRIBE TO MUSE", "Muse の受信開始に失敗" },
    { "CAN'T KEEP UP", "処理が追いつきません" },
    { "OUT OF MEMORY", "メモリ不足" },
    /* Live calls */
    { "Connecting to Muse...", "Muse に通話接続中..." },
    { "Hanging up...", "通話を終了中..." },
    { "Hold yellow to talk", "黄ボタン長押しで通話" },
    { "In a call, press to hang up", "通話中・ボタンで終了" },
    /* Buttons, volume & power */
    { "Speaker on", "スピーカー オン" },
    { "Speaker off", "スピーカー オフ" },
    { "Hold to mute", "長押しでミュート" },
    { "Hold to unmute", "長押しでミュート解除" },
    { "Hold to power off", "長押しで電源オフ" },
    { "Goodbye!", "またね！" },
    { "Couldn't power off", "電源オフできませんでした" },
    { "Phone setup on", "スマホ設定 オン" },
    { "Phone setup: %s", "スマホ設定: %s" },
    { "Phone setup off", "スマホ設定 オフ" },
    { "Resetting...", "リセット中..." },
    { "RESETTING MUSE...", "Muse をリセット中..." },
    { "RESTARTING...", "再起動中..." },
    { "Unplug first", "USB を抜いてください" },
    { "%s: %d%%", "%s: %d%%" },
    { "%s: muted", "%s: ミュート" },
};

static const muse_lang_entry_t MENU[] = {
    /* Settings home & common rows */
    { "Settings", "設定" },
    { "QR", "QR コード" },
    { "AP MODE", "AP モード" },
    { "WEB", "Web 設定" },
    { "AP Mode QR", "AP モード QR" },
    { "Web QR", "Web 設定 QR" },
    { "AP Mode off", "AP モードをオフ" },
    { "Side chat", "サイドチャット" },
    { "SIDE CHAT", "サイドチャット" },
    { "Main chat", "メインチャット" },
    { "Session ID", "セッション ID" },
    { LV_SYMBOL_REFRESH "  Refresh list", LV_SYMBOL_REFRESH "  一覧を更新" },
    { LV_SYMBOL_REFRESH "  Refreshing...", LV_SYMBOL_REFRESH "  更新中..." },
    { LV_SYMBOL_PLUS "  Add side chat", LV_SYMBOL_PLUS "  サイドチャットを追加" },
    { "Wake word", "ウェイクワード" },
    { "Live call", "ライブ通話" },
    { "Sound", "サウンド" },
    { "Watch face", "文字盤" },
    { "Display", "画面" },
    { "Appearance", "外観" },
    { "Avatar", "アバター" },
    { "Passcode", "パスコード" },
    { "Talk", "会話操作" },
    { "Battery", "バッテリー" },
    { "Bluetooth", "Bluetooth" },
    { "Wi-Fi", "Wi-Fi" },
    { "WI-FI", "Wi-Fi" },
    { "Muse", "Muse" },
    { "MUSE", "Muse" },
    { "Run apps", "アプリ実行" },
    { "Apps", "アプリ" },
    { "Phone camera", "スマホカメラ" },
    { "About", "端末情報" },
    { "Power off", "電源オフ" },
    { LV_SYMBOL_POWER "  Power off", LV_SYMBOL_POWER "  電源オフ" },
    { "Restart", "再起動" },
    { "Restarting...", "再起動中..." },
    { "Tap again", "もう一度タップ" },
    { "Tap again to restart", "もう一度タップで再起動" },
    { "Developer", "開発者向け" },
    { "Developer mode", "開発者モード" },
    { "Developer mode on", "開発者モード オン" },
    { "Up", "稼働時間" },
    { "Tests", "テスト" },
    { "2 tests", "2 件のテスト" },
    { "Muse image", "Muse 画像テスト" },
    { "Ask Muse for an image", "Muse に画像をリクエスト" },
    { "Presets", "プリセット" },
    { "Pulses", "パルス" },
    { "Stop", "停止" },
    { "Strength (this test's only; never saved)", "強さ（テスト用のみ・保存されません）" },
    { "Test pulses and presets through the haptics engine, with its safety limits.", "振動パターンのテストを行います（安全上限内で動作）。" },
    { "Any key stops it too. Tests skip the Vibration switch, never the safety limits.", "いずれかのボタンでも停止できます。" },
    { "No tests on this board.", "この端末で利用できるテストはありません。" },
    { "Shortest pulse %u ms", "最短パルス %u ms" },
    { "lengthened to %u ms", "%u ms に延長" },
    { "up to %u s", "最大 %u 秒" },
    { "tap to stop", "タップで停止" },
    { "Can't ask: %s.", "リクエスト失敗: %s" },
    { "Test tone", "テスト音" },
    { "Bench tools: the USB console (>status, >face=, >call, >vib=) and tools/muse/snap.py.",
      "開発用ツール: USB コンソール (>status, >face=, >call, >vib=) と tools/muse/snap.py。" },
    /* Sound page */
    { "Voice notes", "ボイスノート優先" },
    { "Off: hold yellow to talk live, release to listen; blue ends the call. On: hold yellow to send a voice note. Applies to the next call.",
      "オフ: 黄ボタン長押しでライブ通話、青ボタンで終了。オン: 黄ボタン長押しでボイスノート送信（日本語読み上げ）。次の会話から反映されます。" },
    { "Speaker", "スピーカー" },
    { "Volume", "音量" },
    { "Hold speaker for volume", "ボタン押下で音量変更" },
    { "Require holding the speaker button while swiping up or down to change volume.",
      "オンにすると、スピーカーボタンを押したまま上下フリックしたときだけ音量を変更します。" },
    { "Voice level", "読み上げ音量" },
    { "Mic gain", "マイク感度" },
    { "Mic level", "マイク入力" },
    { "Talk at arm's length: the bar should reach green (-30 to -15 dBFS) without going orange.",
      "腕を伸ばした距離で話したとき、バーが緑 (-30〜-15 dBFS) に届きオレンジにならない程度が目安です。" },
#if CONFIG_MUSE_WAKEWORD_MODEL_NEE_GOMA
    { "Listens for \"Hey Muse\" (Off / Screen on / Screen on + USB).",
      "「ねぇ、ごま」でハンズフリー起動します（オフ / 画面点灯中のみ / 点灯中+USB）。" },
#else
    { "Listens for \"Hey Muse\" (Off / Screen on / Screen on + USB).",
      "「Hey Muse」でハンズフリー起動します（オフ / 画面点灯中 / 点灯中+USB）。" },
#endif
    { "Vibration", "バイブレーション" },
    { "Vibrate to talk", "聞き取り時に振動" },
    { "A short buzz when Muse starts listening.", "聞き取り開始時に短く振動します。" },
    /* Display & sleep */
    { "Brightness", "明るさ" },
    { "Text size", "文字サイズ" },
    { "Auto-sleep", "自動スリープ" },
    { "Sleep", "スリープ" },
    { "Screen", "画面" },
    { "Screen timeout", "画面消灯時間" },
    { "Sleep when charged", "充電中も消灯" },
    { "Always", "する" },
    { "Never keeps a lit screen on from when the charger reports full until USB is unplugged.",
      "「しない」にすると、満充電から USB を抜くまで画面を点灯したままにします。" },
    { "Never keeps a lit screen on while USB is in and the battery is at 90% or more.",
      "「しない」にすると、USB 接続中で電池 90% 以上の間は画面を点灯したままにします。" },
    { "On USB the screen times out as on battery. Tap the screen, press a button or plug in USB to wake.",
      "USB 接続中も電池時と同じ時間で消灯します。画面タップ・ボタン押下・USB 接続で点灯します。" },
    { "Lift to wake", "持ち上げて点灯" },
    { "Face-down quiet", "伏せて消音" },
    { "Lift to wake: lift and tilt the screen toward you. Face-down quiet silences playback until you turn it back. Motion controls use extra battery and cannot wake a powered-off device.",
      "持ち上げて点灯: 手前に傾けて画面を点けます。伏せて消音: 伏せている間は再生を無音にします（電池消費が増えます）。" },
    { "Rotation", "画面の回転" },
    { "Upright", "標準 (0°)" },
    { "90\xc2\xb0 clockwise", "右 90°" },
    { "Upside down", "上下反転 (180°)" },
    { "90\xc2\xb0 counterclockwise", "左 90°" },
    { "Auto (up / down)", "自動 (上下反転)" },
    { "held upright", "標準 (0°)" },
    { "turned 90\xc2\xb0 clockwise", "右 90°" },
    { "turned upside down", "上下反転 (180°)" },
    { "turned 90\xc2\xb0 counterclockwise", "左 90°" },
    { "Set up the screen for the watch %s? Confirming restarts the watch.",
      "画面の向きを「%s」に変更しますか？確定すると再起動します。" },
    { "Hold Muse on the screen, or the %s button, to talk.",
      "画面の Muse または %s ボタンを長押しして話します。" },
    { "End %d:%02d", "終了 %d:%02d" },
    { "Screen off", "画面消灯" },
    { LV_SYMBOL_EYE_CLOSE "  Sleep now", LV_SYMBOL_EYE_CLOSE "  今すぐ消灯" },
    /* Actions & values */
    { "Change", "変更" },
    { "Toggle", "切替" },
    { "Open", "開く" },
    { "Select", "選択" },
    { "Close", "閉じる" },
    { "Back", "戻る" },
    { "Reset", "リセット" },
    { "Cancel", "キャンセル" },
    { "Save", "保存" },
    { "Show", "表示" },
    { "Hide", "非表示" },
    { "On", "オン" },
    { "Off", "オフ" },
    { "off", "オフ" },
    { "offline", "オフライン" },
    { "Online", "オンライン" },
    { "Offline", "オフライン" },
    { "Connected", "接続済み" },
    { "Connecting", "接続中" },
    { "Joining", "接続中" },
    { "Starting", "起動中" },
    { "Ready", "待機中" },
    { "Not set", "未設定" },
    { "Not set up", "未設定" },
    { "Not nearby", "圏外" },
    { "Not found", "見つかりません" },
    { "Failed", "失敗" },
    { "Error", "エラー" },
    { "Saved", "保存済み" },
    { "Can't connect", "接続不可" },
    { "Muted", "ミュート" },
    { "Mic only", "マイクのみ" },
    { "No audio", "音声なし" },
    { "No phone", "スマホ未接続" },
    { "Never", "しない" },
    { "10 seconds", "10 秒" },
    { "30 seconds", "30 秒" },
    { "1 minute", "1 分" },
    { "2 minutes", "2 分" },
    { "5 minutes", "5 分" },
    { "30 s", "30 秒" },
    { "1 min", "1 分" },
    { "2 min", "2 分" },
    { "5 min", "5 分" },
    { "10 min", "10 分" },
    { "Small", "小" },
    { "Medium", "中" },
    { "Large", "大" },
    { "Extra small", "極小" },
    { "Extra large", "特大" },
    { "Custom", "カスタム" },
    { "None", "なし" },
    { "Empty", "空" },
    { "Unplug first", "USB を抜いてください" },
    { "Turn passcode on", "パスコードをオンにする" },
    { "Change passcode", "パスコードを変更" },
    { "Lock", "ロック" },
    { "Main", "メイン" },
    { "Screen on", "画面点灯中のみ" },
    { "Screen on + USB", "点灯中 + USB" },
    { "Screen+USB", "点灯+USB" },
    /* Wi-Fi & Proxy */
    { "Password", "パスワード" },
    { "Empty if it's open", "オープン接続なら空欄" },
    { "Other network", "その他のネットワーク" },
    { "Other network...", "その他のネットワーク..." },
    { "Network name", "ネットワーク名" },
    { "Saved networks", "保存済みネットワーク" },
    { "Tap to forget", "タップで削除" },
    { "Hidden", "非公開" },
    { "saved", "保存済み" },
    { "secured", "暗号化" },
    { "open", "オープン" },
    { "saved  ", "保存済み  " },
    { "open  ", "オープン  " },
    { "No networks found", "ネットワークが見つかりません" },
    { LV_SYMBOL_REFRESH "  Scan for networks", LV_SYMBOL_REFRESH "  ネットワークを検索" },
    { "MAC address", "MAC アドレス" },
    { "Muse remembers up to 8 networks and joins the strongest one in range. Tap a saved one twice to forget it.",
      "最大 8 件の Wi-Fi を記憶し、最も電波の強いものに接続します。保存済みを 2 回タップで削除します。" },
    { "Wi-Fi is off", "Wi-Fi がオフです" },
    { "No saved networks. Scan and pick one.", "保存済みの Wi-Fi がありません。検索して選んでください。" },
    { "Joining %s\n%s", "%s に接続中\n%s" },
    { "Connected to %s\n%s", "%s に接続済み\n%s" },
    { "Connected to %s\n%s  -  %d dBm", "%s に接続済み\n%s  -  %d dBm" },
    { "No saved network nearby\nLooking again within a minute", "近くに保存済み Wi-Fi がありません\n1 分以内に再検索します" },
    { "Couldn't join %s\n%s", "%s に接続できませんでした\n%s" },
    { "Scanning...", "検索中..." },
    { "PROXY", "プロキシ" },
    { "Configure Proxy", "プロキシ設定" },
    { "Port", "ポート" },
    { "Username", "ユーザー名" },
    { "Proxy server", "プロキシサーバー" },
    { "Host name or IP", "ホスト名または IP" },
    { "Proxy port", "プロキシポート" },
    { "Proxy username", "プロキシユーザー名" },
    { "Proxy password", "プロキシパスワード" },
    { "Invalid; select mode", "無効です・モードを選んでください" },
    { "Check server, port and authentication", "サーバー・ポート・認証を確認してください" },
    { "Saving...", "保存中..." },
    { "Save failed; try again", "保存に失敗しました・再試行してください" },
    { "Busy or network forgotten; try again", "処理中またはネットワーク削除済み・再試行" },
    { "Cloud connections use this network's proxy. Local traffic stays direct.", "クラウド接続にはこのネットワークのプロキシを使います。ローカル通信は直接接続されます。" },
    /* Muse & Bluetooth */
    { "Phone setup", "スマホ設定" },
    { "SDK token", "SDK トークン" },
    { "Empty keeps the current one; a new one restarts", "空欄で現在のまま・新規入力で再起動" },
    { "Muse server", "Muse サーバー" },
    { "Empty for the default", "空欄でデフォルト" },
    { "Server", "サーバー" },
    { "VM ID", "VM ID" },
    { "Optional", "任意" },
    { "Device token", "デバイストークン" },
    { "Empty keeps the current one", "空欄で現在のまま" },
    { "Test connection", "接続テスト" },
    { "not paired", "未ペアリング" },
    { "paired", "ペアリング済み" },
    { "paired with another SDK token, pair again to use this one", "別の SDK トークンでペアリング済み・再ペアリングが必要です" },
    { "Muse app: %s\n%s", "Muse アプリ: %s\n%s" },
    { "Set here", "ここで設定" },
    { "Set", "設定済み" },
    { "Set, %u chars\n%s", "設定済み (%u 文字)\n%s" },
    { "Set, %u chars", "設定済み (%u 文字)" },
    { "Not a token", "無効なトークン" },
    { "Not allowed", "許可されていません" },
    { "Not saved", "保存できません" },
    { "Pair with the Muse app to use your account; a device token here overrides it, and a long one is easier to send over Bluetooth. The VM ID picks one of your VMs. The SDK token is from gadgets.muse.ai; one set here replaces the firmware's. It shows as its length and the start of its SHA-256, never any of it. Reset pairing is on the Bluetooth page.",
      "Muse アプリとペアリングしてアカウントを使います。VM ID で利用する VM を指定できます。SDK トークンは gadgets.muse.ai で発行し、文字数と SHA-256 の先頭のみ表示されます。ペアリング初期化は Bluetooth 画面にあります。" },
    { "Reset pairing", "ペアリング初期化" },
    { "Resetting...", "リセット中..." },
    { "Tap again to reset", "もう一度タップでリセット" },
    { "Forget paired phones", "ペアリング済みスマホを削除" },
    { "When on, Muse is visible to phones nearby. Set up Wi-Fi and your Muse account in the Muse app, or open tools/muse/ble_setup.html in Chrome, connect, and enter the code Muse shows to pair. Once set up, it takes Wi-Fi and account changes for 10 min after you turn it on.",
      "オンにすると周囲のスマホから検出されます。Muse アプリ等で Wi-Fi やアカウントを設定できます（設定後はオンから 10 分間のみ変更可能）。" },
    { "Visible as %s", "%s として表示中" },
    { "Phone connected\n%s", "スマホ接続中\n%s" },
    { "Paired", "ペアリング済み" },
    { "Waiting for pairing", "ペアリング待機中" },
    { "Ready to pair", "ペアリング待機" },
    { "App connected", "アプリ接続中" },
    { "Confirm pairing", "ペアリング確認" },
    /* Battery page */
    { "Status", "状態" },
    { "Used", "消費量" },
    { "A full charge", "満充電予測" },
    { "Chip asleep", "スリープ率" },
    { "Wakes", "起床回数" },
    { "CPU busy", "CPU 稼働率" },
    { LV_SYMBOL_REFRESH "  Start over", LV_SYMBOL_REFRESH "  計測やり直し" },
    { "Measures from unplugging USB until it's plugged back in. The gauge moves in 1% steps, so give it a few hours. Chip asleep is time in light sleep; CPU busy is time a core was running a task.",
      "USB を抜いてから次に挿すまでを計測します。1% 刻みのため数時間以上でおおよその目安が出ます。" },
    { "%d h %d min", "%d 時間 %d 分" },
    { "%d h %02d min", "%d 時間 %02d 分" },
    { "%d min", "%d 分" },
    { "No battery", "バッテリーなし" },
    { "Unplug USB to start measuring.", "USB を抜くと計測を開始します。" },
    { "On battery for %s", "電池駆動 %s" },
    { "Last run: %s on battery", "前回: 電池駆動 %s" },
    { "lasts ~%d h", "約 %d 時間" },
    { "measuring", "計測中" },
    { "%d%% so far", "これまで %d%%" },
    { "Also kept awake by: %s", "スリープ抑止中: %s" },
    { "On batt", "電池駆動" },
    { "Last run", "前回" },
    /* About & Pairing card */
    { "Model", "モデル" },
    { "FW", "ファームウェア" },
    { "Last reset", "前回のリセット" },
    { "Free memory", "空きメモリ" },
    { "Muse Gadgets. Tap FW five times for developer mode.", "Muse Gadgets。ファームウェアを 5 回タップで開発者モード。" },
    { "Muse Gadgets. Developer mode is on.", "Muse Gadgets。開発者モードはオンです。" },
    { "%d more tap for developer mode", "あと %d 回タップで開発者モード" },
    { "%d more taps for developer mode", "あと %d 回タップで開発者モード" },
    { "Pairing code", "ペアリングコード" },
    { "Enter on phone", "スマホで入力" },
    { "Enter it on your phone", "スマホでコードを入力" },
    { "Press", "押す" },
    { "Press button", "ボタンを押す" },
    { "%s button", "%s ボタン" },
    { "Press the %s button", "%s ボタンを押してください" },
    { "Muse app", "Muse アプリ" },
    { "Pair with Muse", "Muse とペアリング" },
    { "Confirm", "確認" },
    { "Tap Confirm to pair", "確認をタップしてペアリング" },
    { "Turn Muse off?\n\nPress the %s button to turn it back on.", "電源を切りますか？\n\n%s ボタンで再び起動できます。" },
    { "Forget Wi-Fi and the Muse app pairing, then restart?", "Wi-Fi と Muse のペアリングを消去して再起動しますか？" },
};
#endif /* language tables */

static const char *lookup(const muse_lang_entry_t *t, size_t n, const char *en)
{
    for (size_t i = 0; i < n; i++) {
        if (!strcmp(t[i].en, en)) {
            return t[i].text;
        }
    }
    return en;
}

const char *muse_lang_status(const char *en)
{
    return lookup(STATUS, sizeof(STATUS) / sizeof(STATUS[0]), en);
}

const char *muse_lang_message(const char *en)
{
    return lookup(MESSAGES, sizeof(MESSAGES) / sizeof(MESSAGES[0]), en);
}

const char *muse_lang_menu(const char *en)
{
    return lookup(MENU, sizeof(MENU) / sizeof(MENU[0]), en);
}

/* LVGL's Montserrat has ASCII and its symbols; fonts/muse_font_vi_<px>.c has
 * Montserrat's Vietnamese letters at the same size and baseline, and
 * fonts/muse_font_pt_<px>.c its Portuguese ones (with 16 px for the touch
 * settings pages). For Japanese (CONFIG_MUSE_UI_LANG_JA), fall back to the
 * built-in CJK font (Noto Sans JP 16/20/24 px on StopWatch). */
#if CONFIG_MUSE_UI_LANG_JA
#if CONFIG_MUSE_CJK_FONT_NOTO_JP
#include "fonts/muse_font_part.h"
#elif CONFIG_MUSE_CJK_FONT_NOTO
LV_FONT_DECLARE(muse_font_cjk_noto_16)
#elif CONFIG_MUSE_CJK_FONT
LV_FONT_DECLARE(muse_font_cjk_16)
#endif

const lv_font_t *muse_lang_montserrat(const lv_font_t *font)
{
    if (!font || font->fallback) {
        return font;
    }
    static const lv_font_t *bases[8];
    static lv_font_t copies[8];
    for (size_t i = 0; i < 8; i++) {
        if (bases[i] == font) {
            return &copies[i];
        }
        if (!bases[i]) {
            copies[i] = *font;
#if CONFIG_MUSE_CJK_FONT_NOTO_JP
            copies[i].fallback = muse_font_cjk_jp_for(font);
#elif CONFIG_MUSE_CJK_FONT_NOTO
            copies[i].fallback = &muse_font_cjk_noto_16;
#elif CONFIG_MUSE_CJK_FONT
            copies[i].fallback = &muse_font_cjk_16;
#endif
            bases[i] = font;
            return &copies[i];
        }
    }
    return font;
}
#else
#if CONFIG_MUSE_UI_LANG_VI
#define LANG_FONT(px) muse_font_vi_##px
#else
#define LANG_FONT(px) muse_font_pt_##px
#define LANG_FONT_16 1
#endif
#if LV_FONT_MONTSERRAT_12
LV_FONT_DECLARE(LANG_FONT(12))
#endif
LV_FONT_DECLARE(LANG_FONT(14))
#if LANG_FONT_16 && LV_FONT_MONTSERRAT_16
LV_FONT_DECLARE(LANG_FONT(16))
#endif
LV_FONT_DECLARE(LANG_FONT(20))
LV_FONT_DECLARE(LANG_FONT(28))

const lv_font_t *muse_lang_montserrat(const lv_font_t *font)
{
    static const struct {
        const lv_font_t *base, *letters;
    } SIZES[] = {
#if LV_FONT_MONTSERRAT_12
        { &lv_font_montserrat_12, &LANG_FONT(12) },
#endif
        { &lv_font_montserrat_14, &LANG_FONT(14) },
#if LANG_FONT_16 && LV_FONT_MONTSERRAT_16
        { &lv_font_montserrat_16, &LANG_FONT(16) },
#endif
        { &lv_font_montserrat_20, &LANG_FONT(20) },
        { &lv_font_montserrat_28, &LANG_FONT(28) },
    };
    static lv_font_t copies[sizeof(SIZES) / sizeof(SIZES[0])];
    for (size_t i = 0; i < sizeof(SIZES) / sizeof(SIZES[0]); i++) {
        if (font == SIZES[i].base) {
            if (!copies[i].get_glyph_dsc) {
                copies[i] = *font;
                copies[i].fallback = SIZES[i].letters;
            }
            return &copies[i];
        }
    }
    return font;
}
#endif
#else
const char *muse_lang_status(const char *en)
{
    return en;
}

const char *muse_lang_message(const char *en)
{
    return en;
}

const char *muse_lang_menu(const char *en)
{
    return en;
}

#if !CONFIG_MUSE_UI_FREEINK
const lv_font_t *muse_lang_montserrat(const lv_font_t *font)
{
    return font;
}
#endif
#endif

#if !CONFIG_MUSE_UI_FREEINK
#if CONFIG_MUSE_LATIN_FONT
LV_FONT_DECLARE(muse_font_latin_16)
#endif

#if CONFIG_MUSE_CJK_FONT_NOTO_JP   /* museStopWatch */
#include "fonts/muse_font_part.h"
#define LABEL_CJK_FONT muse_font_cjk_noto_jp_16
#elif CONFIG_MUSE_CJK_FONT_NOTO
LV_FONT_DECLARE(muse_font_cjk_noto_16)
#define LABEL_CJK_FONT muse_font_cjk_noto_16
#elif CONFIG_MUSE_CJK_FONT_24
LV_FONT_DECLARE(muse_font_cjk_24)
#define LABEL_CJK_FONT muse_font_cjk_24
#elif CONFIG_MUSE_CJK_FONT
LV_FONT_DECLARE(muse_font_cjk_16)
#define LABEL_CJK_FONT muse_font_cjk_16
#endif

const lv_font_t *muse_lang_label_font(const char *text, const lv_font_t *plain)
{
#if CONFIG_MUSE_CJK_FONT
    if (muse_text_has_cjk(text)) {
#if CONFIG_MUSE_CJK_FONT_NOTO_JP   /* museStopWatch */
        if (plain && !plain->fallback && plain->line_height >= 16) {
            static const lv_font_t *plain_base[4];
            static lv_font_t plain_copy[4];
            for (size_t i = 0; i < 4; i++) {
                if (plain_base[i] == plain) {
                    return &plain_copy[i];
                }
                if (!plain_base[i]) {
                    plain_copy[i] = *plain;
                    plain_copy[i].fallback = muse_font_cjk_jp_for(plain);
                    plain_base[i] = plain;
                    return &plain_copy[i];
                }
            }
        }
#endif
        /* The 16 px CJK fonts have no ASCII: a copy that falls back to
         * unscii-16, or with CONFIG_MUSE_LATIN_FONT to the accented font
         * (ASCII included), draws a mixed label's other letters too. The
         * 24 px font has ASCII; the fallback adds accented letters. */
        static lv_font_t cjk_fb;
        if (!cjk_fb.get_glyph_dsc) {
            cjk_fb = LABEL_CJK_FONT;
#if CONFIG_MUSE_LATIN_FONT
            cjk_fb.fallback = &muse_font_latin_16;
#else
            cjk_fb.fallback = &lv_font_unscii_16;
#endif
        }
        return &cjk_fb;
    }
#endif
#if CONFIG_MUSE_LATIN_FONT
    if (muse_text_has_latin(text)) {
        return &muse_font_latin_16;
    }
#endif
    (void)text;
    return plain;
}
#endif

#if CONFIG_MUSE_UI_LANG_PT_BR
/* The letters fonts/muse_font_pt_<px>.c and the caption font have. */
static bool pt_letter(uint32_t c)
{
    static const char LETTERS[] = "ÀÁÂÃÇÉÊÍÓÔÕÚÜàáâãçéêíóôõúü";
    const unsigned char *p = (const unsigned char *)LETTERS;
    while (*p) {
        uint32_t l = ((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F);
        if (l == c) {
            return true;
        }
        p += 2;
    }
    return false;
}
#endif

bool muse_lang_showable(const char *text)
{
#if CONFIG_MUSE_UI_LANG_PT_BR
    bool accented = false;
    for (const unsigned char *p = (const unsigned char *)text; *p;) {
        if (*p < 0x80) {
            p++;
        } else if ((p[0] & 0xE0) == 0xC0 && (p[1] & 0xC0) == 0x80
                   && pt_letter(((uint32_t)(p[0] & 0x1F) << 6) | (p[1] & 0x3F))) {
            accented = true;
            p += 2;
        } else {
            return false;   /* anything else is folded to ASCII, as before */
        }
    }
    return accented;
#else
    (void)text;
    return false;
#endif
}
