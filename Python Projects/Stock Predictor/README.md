📈 Stock Prediction Web App

A Python-based stock prediction web application built with Streamlit. The app retrieves historical stock data using yFinance, visualizes prices with Plotly, and uses Meta Prophet to generate future stock price forecasts.

⚠️ Disclaimer: This project is for educational purposes only and is not financial advice.

🚀 Features
🔎 Enter any stock ticker supported by Yahoo Finance
📊 View historical stock data
📈 Interactive Open/Close price charts
📅 Choose a prediction period of 1–4 years
🤖 Generate forecasts using Meta Prophet
📉 View predicted stock prices
❌ Handles invalid or unavailable ticker symbols
🛠️ Technologies
Python — Core programming language
Streamlit — Web application
yFinance — Stock market data
Pandas — Data processing
Plotly — Interactive visualizations
Meta Prophet — Time-series forecasting
⚙️ How It Works
User enters stock ticker
          ↓
     Yahoo Finance
          ↓
 Historical Stock Data
          ↓
    Data Processing
       ↙       ↘
Plotly Chart   Prophet Model
                  ↓
            Future Forecast
                  ↓
          Prediction Graph

The application downloads historical stock data based on the ticker entered by the user. The historical Open and Close prices are displayed using Plotly, while the closing price data is prepared and passed to Prophet for time-series forecasting.

💻 Installation
1. Clone the Repository
git clone https://github.com/YOUR-USERNAME/YOUR-REPOSITORY.git
cd YOUR-REPOSITORY
2. Create a Virtual Environment
python3 -m venv .venv
source .venv/bin/activate
3. Install Dependencies
pip install -r requirements.txt
4. Run the Application
streamlit run StockPredictor.py

The application will open locally at:

http://localhost:8501
🧠 What I Learned

This project helped me develop practical experience with:

Python virtual environments and package management
Retrieving and processing financial datasets
Pandas DataFrames
Interactive data visualization with Plotly
Building web applications with Streamlit
Time-series forecasting with Prophet
Handling changing library APIs and compatibility issues
Debugging Python applications
Using Git and GitHub to manage projects


🔮 Future Improvements

- Add technical indicators such as moving averages

- Add more detailed forecast visualizations

- Allow users to select custom historical date ranges

- Add stock comparison functionality


👨‍💻 Author

Koushik Khan

Interested in AI, robotics, computer vision, software engineering, and mechanical engineering.

⭐ This project was created as part of my journey learning Python, data science, and machine learning.
