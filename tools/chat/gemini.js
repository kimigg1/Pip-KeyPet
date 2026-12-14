// Executed in a dedicated browse tab. Request data is inserted as a JSON literal.
const p = __QUESTION__;
await page.goto(p.url);
const box = page.getByRole("textbox", {name:/запрос|prompt|Gemini/i}).first();
await box.waitFor({timeout:30000});
await page.waitForTimeout(3100);
if(p.url.endsWith("/app") ? !/\/app\/?$/.test(page.url()) : !page.url().startsWith(p.url))
    return {error:"chat"};
if((await box.innerText()).trim()) return {error:"draft"};
const replies=page.locator("message-content");
const n=await replies.count();
await box.click();
await box.fill(p.text);
await page.waitForTimeout(650);
if(!(await box.innerText()).trim()) return {error:"empty"};
const send=page.getByRole("button",{name:/^Отправить сообщение|^Send message/i}).first();
if(await send.count()) await send.click();
else await page.keyboard.press("Enter");
const stop=page.locator('button[aria-label*="Остановить генерацию"],button[aria-label*="Stop response" i],button[aria-label*="Stop generating" i]');
let previous="";
for(let i=0;i<90;i++){
    await page.waitForTimeout(1000);
    if(await replies.count()<=n || await stop.count()) continue;
    const answer=await page.evaluate(()=>{
        const mc=Array.from(document.querySelectorAll("message-content")).pop();
        if(!mc) return "";
        return (mc.querySelector(".markdown")||mc).innerText.split("\nПродолжим")[0].trim();
    });
    if(answer && answer===previous) return {answer,url:page.url()};
    previous=answer;
}
return {error:"timeout"};
