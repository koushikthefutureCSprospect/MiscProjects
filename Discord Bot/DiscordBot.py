import os
from dotenv import load_dotenv
import discord 

load_dotenv()
TOKEN = os.getenv("DISCORD_TOKEN")

class Client(discord.Client):
    async def on_ready(self):
        print(f'Logged on as {self.user} and ready to rumble!')

    async def on_message(self, message):
        if message.author == self.user:
            return

        if message.content.startswith('hello') or message.content.startswith("Hello"):
            await message.channel.send(f'Whats Poppin {message.author}')

        if message.content.startswith('bye') or message.content.startswith("cya"):
            await message.channel.send(f'Peace out {message.author}') 

    async def on_reaction_add(self, reaction, user):
        await reaction.message.channel.send('Why u reacting lil boy')

    async def on_message_edit(self, before, after):
        if before.author == self.user:
            return
        
        await after.channel.send(f'{after.author} edited their message')
        await after.channel.send(
                                f'Before: {before.content}\n'
                                f'After: {after.content}')

    

intents = discord.Intents.default()
intents.message_content = True


client = Client(intents=intents)
client.run(TOKEN) #Add your own Client ID         