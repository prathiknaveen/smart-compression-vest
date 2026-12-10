const SMARTVEST_COOLDOWN_SECONDS = 60;
const SMARTVEST_FALL_COOLDOWN_KEY = 'SMARTVEST_TELEGRAM_FALL_COOLDOWN';
const SMARTVEST_TEST_COOLDOWN_KEY = 'SMARTVEST_TELEGRAM_TEST_COOLDOWN';

function jsonResponse(data) {
  return ContentService.createTextOutput(JSON.stringify(data))
    .setMimeType(ContentService.MimeType.JSON);
}

function doGet(e) {
  return ContentService
    .createTextOutput('SmartVest Telegram Emergency Backend is ONLINE')
    .setMimeType(ContentService.MimeType.TEXT);
}

function getEmergencyConfig() {
  const props = PropertiesService.getScriptProperties();
  const apiKey = props.getProperty('EMERGENCY_API_KEY');
  const botToken = props.getProperty('TELEGRAM_BOT_TOKEN');
  const rawChatIds = props.getProperty('TELEGRAM_CHAT_IDS') || '[]';

  if (!apiKey) throw new Error('EMERGENCY_API_KEY is missing');
  if (!botToken) throw new Error('TELEGRAM_BOT_TOKEN is missing');

  let chatIds;
  try {
    chatIds = JSON.parse(rawChatIds);
  } catch (err) {
    throw new Error('TELEGRAM_CHAT_IDS must be a JSON array');
  }

  if (!Array.isArray(chatIds) || chatIds.length === 0) {
    throw new Error('TELEGRAM_CHAT_IDS must contain at least one chat ID');
  }

  chatIds = [...new Set(chatIds.map(id => String(id).trim()))];
  if (chatIds.some(id => !/^-?\d+$/.test(id))) {
    throw new Error('TELEGRAM_CHAT_IDS contains an invalid chat ID');
  }

  return {apiKey, botToken, chatIds};
}

function sendTelegramMessage(config, chatId, message) {
  const url = 'https://api.telegram.org/bot' + config.botToken + '/sendMessage';
  const response = UrlFetchApp.fetch(url, {
    method: 'post',
    contentType: 'application/json',
    payload: JSON.stringify({
      chat_id: chatId,
      text: message,
      disable_web_page_preview: true
    }),
    muteHttpExceptions: true
  });

  let body;
  try {
    body = JSON.parse(response.getContentText());
  } catch (err) {
    body = {};
  }

  const accepted = response.getResponseCode() >= 200 &&
    response.getResponseCode() < 300 && body.ok === true;

  return {
    accepted: accepted,
    messageId: body.result && body.result.message_id || null,
    error: accepted ? null : (body.description || 'Telegram API request failed')
  };
}

function sendTelegramToContacts(config, message) {
  const results = config.chatIds.map(chatId => {
    try {
      const result = sendTelegramMessage(config, chatId, message);
      return {chatId: chatId, ...result};
    } catch (err) {
      return {
        chatId: chatId,
        accepted: false,
        messageId: null,
        error: String(err.message || err)
      };
    }
  });

  const acceptedCount = results.filter(result => result.accepted).length;
  return {
    success: acceptedCount === results.length,
    acceptedCount: acceptedCount,
    totalContacts: results.length,
    results: results
  };
}

function formatVital(value, suffix, decimals) {
  const n=Number(value);
  if(value===null||value===undefined||value===''||!Number.isFinite(n)||n<=0)return 'Unavailable';
  return (decimals===undefined?Math.round(n):n.toFixed(decimals))+suffix;
}
function buildHealthReport(data,isTest,timestamp){
  const m=data.measurements||{};
  const temp=Number(m.temperature_c);
  const tempF=m.temperature_c===null||m.temperature_c===undefined||!Number.isFinite(temp)?'Unavailable':(temp*9/5+32).toFixed(2)+' °F';
  const title=isTest?'✅ SMARTVEST HEALTH REPORT, TEST':'🚨 SMARTVEST EMERGENCY ALERT';
  const location=data.maps_url&&/^https:\/\/www\.google\.com\/maps\?q=/.test(data.maps_url)?'\nLocation: '+data.maps_url:'';
  return title+'\n\n❤️ Heart Rate: '+formatVital(m.heart_rate_bpm,' BPM')+
    '\n🩸 SpO₂: '+formatVital(m.spo2_percent,'%')+
    '\n🌡️ Temperature: '+tempF+
    '\n📈 ECG Readings: '+(data.waveform_png_base64?'Waveform image attached':'Waveform unavailable')+
    location+'\nTime: '+timestamp+'\n\n'+
    (isTest?'Test notification. No fall detected.':'Possible fall detected and not cancelled. Please check the wearer immediately.');
}
function sendTelegramPhoto(config,chatId,base64,caption){
  if(!base64)return {accepted:false,error:'No waveform image provided'};
  if(typeof base64!=='string'||base64.length>4000000||!/^[A-Za-z0-9+/=]+$/.test(base64))return {accepted:false,error:'Invalid waveform image'};
  const blob=Utilities.newBlob(Utilities.base64Decode(base64),'image/png','SmartVest_Waveform.png');
  const response=UrlFetchApp.fetch('https://api.telegram.org/bot'+config.botToken+'/sendPhoto',{
    method:'post',payload:{chat_id:chatId,photo:blob,caption:caption||'SmartVest ECG Readings'},muteHttpExceptions:true
  });
  let result={};try{result=JSON.parse(response.getContentText())}catch(e){}
  return {accepted:response.getResponseCode()===200&&result.ok===true,error:result.description||null};
}
function sendHealthReport(config,message,waveform){
  const results=config.chatIds.map(chatId=>{
    try{
      const msg=sendTelegramMessage(config,chatId,message);
      let photo=null;
      if(msg.accepted&&waveform){try{photo=sendTelegramPhoto(config,chatId,waveform,'SmartVest Waveform Recording')}catch(e){photo={accepted:false,error:String(e)}}}
      return {chatId,accepted:msg.accepted,messageId:msg.messageId,photoAccepted:photo?photo.accepted:false,photoError:photo?photo.error:null,error:msg.error};
    }catch(e){return {chatId,accepted:false,error:String(e)}}
  });
  const acceptedCount=results.filter(r=>r.accepted).length;
  return {success:acceptedCount===results.length&&(!waveform||results.every(r=>r.photoAccepted)),acceptedCount,totalContacts:results.length,results};
}

function doPost(e) {
  try {
    if (!e || !e.postData || !e.postData.contents) {
      console.log('SmartVest webhook rejected: missing request data');
      return jsonResponse({success: false, error: 'Missing request data'});
    }

    let data;
    try {
      data = JSON.parse(e.postData.contents);
    } catch (err) {
      console.log('SmartVest webhook rejected: invalid JSON');
      return jsonResponse({success: false, error: 'Invalid JSON'});
    }

    if (!data || typeof data !== 'object' || Array.isArray(data)) {
      return jsonResponse({success: false, error: 'Invalid request'});
    }

    const expectedKey = PropertiesService.getScriptProperties()
      .getProperty('EMERGENCY_API_KEY');
    const keyValid = Boolean(expectedKey) &&
      typeof data.apiKey === 'string' && data.apiKey === expectedKey;

    // Diagnostic information: never log the actual secret or bot token.
    console.log('SmartVest webhook event: ' + String(data.event || '(missing)'));
    console.log('SmartVest API key valid: ' + keyValid);

    if (!keyValid) {
      console.log('SmartVest webhook rejected: unauthorized');
      return jsonResponse({success: false, error: 'Unauthorized'});
    }

    // The dashboard currently uses this event for its test button.
    const isTest = data.event === 'test_emergency_webhook' && data.test === true;
    const isFall = data.event === 'FALL_DETECTED';

    if (!isTest && !isFall) {
      console.log('SmartVest webhook rejected: unsupported event');
      return jsonResponse({
        success: false,
        error: 'Unsupported event; expected FALL_DETECTED or test_emergency_webhook with test=true'
      });
    }

    const config = getEmergencyConfig();
    const lock = LockService.getScriptLock();
    if (!lock.tryLock(5000)) {
      return jsonResponse({success: false, error: 'Emergency request already processing'});
    }

    try {
      const cache = CacheService.getScriptCache();
      const cooldownKey = isTest ? SMARTVEST_TEST_COOLDOWN_KEY : SMARTVEST_FALL_COOLDOWN_KEY;
      if (cache.get(cooldownKey)) {
        console.log('SmartVest webhook blocked: ' + (isTest ? 'test' : 'fall') + ' cooldown');
        return jsonResponse({
          success: false,
          error: isTest ? 'Telegram test cooldown active' : 'Telegram emergency cooldown active'
        });
      }

      // Reserve cooldown to prevent concurrent duplicate messages.
      cache.put(cooldownKey, '1', SMARTVEST_COOLDOWN_SECONDS);

      const timestamp = Utilities.formatDate(new Date(), Session.getScriptTimeZone(), 'yyyy-MM-dd HH:mm:ss z');
      const message=buildHealthReport(data,isTest,timestamp);
      const result=sendHealthReport(config,message,data.waveform_png_base64||null);
      if (result.acceptedCount === 0) {
        cache.remove(cooldownKey);
      }
      console.log('SmartVest Telegram result: event=' + data.event +
        ', accepted=' + result.acceptedCount + '/' + result.totalContacts);
      return jsonResponse(result);
    } finally {
      lock.releaseLock();
    }
  } catch (err) {
    console.error('SmartVest webhook error: ' + String(err.message || err));
    return jsonResponse({success: false, error: String(err.message || err)});
  }
}

function checkEmergencySetup() {
  const config = getEmergencyConfig();
  Logger.log('Telegram emergency settings verified; contacts: ' + config.chatIds.length);
}

// Direct test of the Telegram bot, bypassing the webhook.
function sendTestTelegram() {
  const config = getEmergencyConfig();
  const result = sendTelegramToContacts(config,
    '✅ SMARTVEST TEST NOTIFICATION\n\n' +
    'Telegram emergency messaging is connected. This is only a test; no fall was detected.');
  Logger.log(JSON.stringify(result));
  if (result.acceptedCount === 0) {
    throw new Error('Telegram test failed: ' + JSON.stringify(result.results));
  }
}

// Test the same event the dashboard's test button sends.
function testDashboardWebhook() {
  const props = PropertiesService.getScriptProperties();
  const request = {
    postData: {
      contents: JSON.stringify({
        apiKey: props.getProperty('EMERGENCY_API_KEY'),
        event: 'test_emergency_webhook',
        test: true,
        time: new Date().toISOString()
      })
    }
  };
  Logger.log(doPost(request).getContent());
}

// Test a verified fall without using the ESP32; sends an emergency alert.
function testEmergencyWebhook() {
  const props = PropertiesService.getScriptProperties();
  const request = {
    postData: {
      contents: JSON.stringify({
        apiKey: props.getProperty('EMERGENCY_API_KEY'),
        event: 'FALL_DETECTED',
        device: 'SmartVest TEST'
      })
    }
  };
  Logger.log(doPost(request).getContent());
}

function clearEmergencyCooldownForTesting() {
  const cache = CacheService.getScriptCache();
  cache.remove(SMARTVEST_FALL_COOLDOWN_KEY);
  cache.remove(SMARTVEST_TEST_COOLDOWN_KEY);
  Logger.log('Telegram test and fall cooldowns cleared for testing');
}
